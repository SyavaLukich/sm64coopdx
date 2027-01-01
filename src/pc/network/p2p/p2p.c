#include "p2p.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdint.h>
#include "socket.h" // platform socket API (moved here in phase 7)
#include "pc/configfile.h"
#include "pc/debuglog.h"
#include "pc/djui/djui_popup.h"

/* P2P-транспорт: NS_P2P. См. p2p.h и docs/p2p_plan.md (фазы 2 и 4).
 * Переиспользует только платформные socket_initialize/socket_shutdown
 * (socket_linux.c / socket_windows.c); сам является полноценной заменой
 * socket-транспорта (удаление последнего — фаза 7).
 *
 * Таблица sPeers индексируется localIndex'ами NetworkPlayer'ов (как у
 * socket-транспорта): слот 0 — локальный игрок, пир. Хост у клиента —
 * обычный слот (1), его endpoint до создания хост-NetworkPlayer'а живёт
 * в sHostAddr (резолв из конфига при initialize) и переезжает в слот при
 * save_id(). До привязки пакеты хоста приходят с UNKNOWN_LOCAL_INDEX и
 * проходят только по allowlist'у packet_receive (фаза 3).
 */

struct P2PPeer {
    struct sockaddr_in6 addr;
    bool hasAddr;
    bool punched;
    s64 networkId;
};

static SOCKET sSocket = INVALID_SOCKET;
static struct P2PPeer sPeers[MAX_PLAYERS];
/* Source-адрес последнего принятого датаграмма. Как и в socket-транспорте,
 * save_id() копирует его в слот пира: хост узнаёт endpoint клиента из
 * его JOIN_REQUEST именно так (обработка пакета синхронна с recv). */
static struct sockaddr_in6 sRxAddr;
/* Endpoint хоста до привязки к слоту (только роль клиента). */
static struct sockaddr_in6 sHostAddr;
static bool sHostHasAddr = false;
static bool sHostPunched = false;
static u8 sHostLocalIndex = UNKNOWN_LOCAL_INDEX;
static u64 sSessionToken = 0;
static u32 sPunchTimer = 0;
static bool sPunchWarned = false;
/* P2P phase 6: публичный endpoint хоста для инвайтов (Discord/панель хоста). */
static u16 sBoundPort = 0;
static char sSelfIp[64] = { 0 };

/* --- Фаза 9: резервные каналы (реле через хоста / standalone-реле) --- */
/* Конверты транспорта (префикс перед пакетом). Типы пакетов < 59,
 * PACKET_CUSTOM = 255 — маркеры 0xF2/0xFE свободны. */
#define P2P_RELAY_MARKER 0xF2    /* [0xF2][srcGlobal][packet] — через реле */
#define P2P_VIAHOST_MARKER 0xFE  /* [0xFE][srcGlobal][packet] — через хоста */
#define P2P_RELAY_DEFAULT_PORT 7779
#define P2P_VIAHOST_AFTER_FRAMES 120 /* ~2 с без punch'а — релеим через хоста */

static u32 sUnpunchedFrames[MAX_PLAYERS];
static bool sRelayConfigured = false;
static struct sockaddr_in6 sRelayAddr;
static char sRelayAddrStr[MAX_CONFIG_STRING] = { 0 }; /* нормализованный "IP:port" */
static char sRelayRoomStr[MAX_CONFIG_STRING] = { 0 };
static u32 sRelayRoomCode = 0;
static u8 sRelaySlot = 0xFF; /* 0xFF — слот релея ещё не назначен */
static u8 sSlotByGlobal[256]; /* global -> relay slot (0xFF = неизвестно) */
static u32 sRelayJoinTimer = 0;
static bool sRelayFailedWarned = false;
/* Раньше жило в socket.c; socket-транспорт исключён из сборки в фазе 6. */
char gGetHostName[MAX_CONFIG_STRING] = "";

#define P2P_PUNCH_INTERVAL_FRAMES 30 /* ~0.5 с при 60 fps */
#define P2P_PUNCH_WARN_FRAMES (30 * 10) /* popup после ~10 с безуспешного punch'а */

/* --- Внутренние хелперы --- */

static bool p2p_addr_equal(const struct sockaddr_in6* a, const struct sockaddr_in6* b) {
    return memcmp(a, b, sizeof(struct sockaddr_in6)) == 0;
}

static void p2p_bind_peer(u8 localIndex, const struct sockaddr_in6* addr) {
    if (localIndex >= MAX_PLAYERS) { return; }
    struct P2PPeer* peer = &sPeers[localIndex];
    if (!peer->hasAddr || !p2p_addr_equal(&peer->addr, addr)) {
        /* новый endpoint (ремаппинг NAT / переподключение) — пробиваем заново */
        peer->punched = false;
        sUnpunchedFrames[localIndex] = 0;
    }
    /* фаза 9: в реле-режиме пробивка не нужна — трафик идёт через реле */
    if (sRelayConfigured) { peer->punched = true; }
    peer->addr = *addr;
    peer->hasAddr = true;
}

static bool p2p_host_punched(void) {
    if (sHostLocalIndex != UNKNOWN_LOCAL_INDEX) {
        return sPeers[sHostLocalIndex].punched;
    }
    return sHostPunched;
}

/* Пришёл ли пакет (по localIndex) от хоста? На клиенте до привязки слота
 * хост приходит с UNKNOWN (его endpoint ещё не в таблице, но packets от
 * него идентифицируются по sHostAddr в update()); после привязки — по
 * слоту хоста или по типу NetworkPlayer'а. */
static bool p2p_sender_is_host(u8 localIndex) {
    if (localIndex == UNKNOWN_LOCAL_INDEX) { return true; }
    if (localIndex == sHostLocalIndex) { return true; }
    if (localIndex < MAX_PLAYERS && gNetworkPlayers[localIndex].type == NPT_HOST) { return true; }
    return false;
}

static void p2p_generate_session_token(void) {
    /* The seed must differ between processes started in the same second
     * (phase 8: a promoted peer's token must not collide with the dead
     * host's — plain srand(time(NULL)) produced identical tokens).
     * The ASLR address of a static has a different value per process. */
    static volatile unsigned char tokenSeedAnchor = 0;
    unsigned int seed = (unsigned int)time(NULL) ^ (unsigned int)(uintptr_t)&tokenSeedAnchor;
    srand(seed);
    do {
        sSessionToken = ((u64)(u32)rand() << 48)
                      ^ ((u64)(u32)rand() << 32)
                      ^ ((u64)(u32)rand() << 16)
                      ^ ((u64)(u32)rand())
                      ^ ((u64)(u32)time(NULL) << 32);
    } while (sSessionToken == 0);
}

/* Первый пригодный адрес из результата getaddrinfo — в sockaddr_in6
 * (IPv4 — в IPv6-mapped форму, как resolve_domain() в socket-транспорте). */
static bool p2p_addrinfo_to_in6(struct addrinfo* ai, struct sockaddr_in6* out) {
    for (struct addrinfo* i = ai; i != NULL; i = i->ai_next) {
        if (i->ai_addr->sa_family == AF_INET6) {
            struct sockaddr_in6* p = (struct sockaddr_in6*)i->ai_addr;
            memcpy(&out->sin6_addr, &p->sin6_addr, sizeof(struct in6_addr));
            return true;
        } else if (i->ai_addr->sa_family == AF_INET) {
            struct sockaddr_in6 mapped;
            struct sockaddr_in* p = (struct sockaddr_in*)i->ai_addr;
            memset(&mapped, 0, sizeof(mapped));
            mapped.sin6_addr.s6_addr[10] = 0xff;
            mapped.sin6_addr.s6_addr[11] = 0xff;
            memcpy(&mapped.sin6_addr.s6_addr[12], &p->sin_addr, sizeof(p->sin_addr));
            memcpy(&out->sin6_addr, &mapped.sin6_addr, sizeof(struct in6_addr));
            return true;
        }
    }
    return false;
}

/* Resolves configJoinIp into the address part of addr (порт — у вызывающего). */
static bool p2p_resolve_host(struct sockaddr_in6* addr) {
    struct addrinfo hints;
    struct addrinfo* result = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_socktype = SOCK_DGRAM;

    int error = getaddrinfo(configJoinIp, NULL, &hints, &result);
    if (error != 0 || result == NULL) {
        LOG_ERROR("p2p: getaddrinfo(%s) failed: %s", configJoinIp, gai_strerror(error));
        if (result != NULL) { freeaddrinfo(result); }
        return false;
    }

    bool found = p2p_addrinfo_to_in6(result, addr);
    freeaddrinfo(result);
    if (!found) { LOG_ERROR("p2p: no usable address for %s", configJoinIp); }
    return found;
}

/* Парсит signaling-строку "IP:порт" (IPv6 — в квадратных скобках) обратно
 * в sockaddr_in6. Возвращает false на мусоре (указатель не трогает). */
static bool p2p_parse_endpoint(const char* str, struct sockaddr_in6* out) {
    if (str == NULL || str[0] == '\0') { return false; }

    const char* colon = strrchr(str, ':');
    if (colon == NULL) { return false; }

    const char* host = str;
    size_t hostLen = (size_t)(colon - str);
    if (hostLen >= 2 && str[0] == '[' && str[hostLen - 1] == ']') {
        host = str + 1;
        hostLen -= 2;
    }
    if (hostLen == 0 || hostLen >= 64) { return false; }

    char hostBuf[64];
    memcpy(hostBuf, host, hostLen);
    hostBuf[hostLen] = '\0';

    int port = atoi(colon + 1);
    if (port <= 0 || port > 65535) { return false; }

    struct addrinfo hints;
    struct addrinfo* result = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_family = AF_UNSPEC;

    if (getaddrinfo(hostBuf, NULL, &hints, &result) != 0 || result == NULL) {
        if (result != NULL) { freeaddrinfo(result); }
        return false;
    }

    memset(out, 0, sizeof(*out));
    out->sin6_family = AF_INET6;
    out->sin6_port = htons((u16)port);
    bool ok = p2p_addrinfo_to_in6(result, out);
    freeaddrinfo(result);
    return ok;
}

static const char* p2p_format_endpoint(const struct sockaddr_in6* addr, char* buf, size_t bufSize) {
    char ip[INET6_ADDRSTRLEN];
    if (inet_ntop(AF_INET6, &addr->sin6_addr, ip, sizeof(ip)) == NULL) { return NULL; }
    if (strchr(ip, ':') != NULL) {
        snprintf(buf, bufSize, "[%s]:%u", ip, (unsigned int)ntohs(addr->sin6_port));
    } else {
        snprintf(buf, bufSize, "%s:%u", ip, (unsigned int)ntohs(addr->sin6_port));
    }
    return buf;
}

static int p2p_socket_bind(SOCKET socket, unsigned int port) {
    struct sockaddr_in6 rxAddr;
    memset(&rxAddr, 0, sizeof(rxAddr));
    rxAddr.sin6_family = AF_INET6;
    rxAddr.sin6_port = htons((u16)port);
    rxAddr.sin6_addr = in6addr_any;

    int rc = bind(socket, (SOCKADDR*)&rxAddr, sizeof(rxAddr));
    if (rc != 0) {
        LOG_ERROR("p2p: bind failed with error %d", SOCKET_LAST_ERROR);
    }
    return rc;
}

static int p2p_socket_send(SOCKET socket, const struct sockaddr_in6* addr, const u8* buffer, u16 bufferLength) {
    int rc = sendto(socket, (const char*)buffer, bufferLength, 0, (const struct sockaddr*)addr, sizeof(struct sockaddr_in6));
    if (rc != SOCKET_ERROR) { return NO_ERROR; }

    int error = SOCKET_LAST_ERROR;
    if (error == SOCKET_EWOULDBLOCK) { return NO_ERROR; }

    LOG_ERROR("p2p: sendto failed with error: %d", error);
    return rc;
}

/* Определить основной исходящий IP через UDP-connect трюк: connect()
 * на UDP не отправляет пакетов, getsockname показывает локальный IP. */
static void p2p_detect_self_ip(void) {
    sSelfIp[0] = '\0';
    SOCKET probe = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (probe == INVALID_SOCKET) { return; }

    struct sockaddr_in probeAddr = { 0 };
    probeAddr.sin_family = AF_INET;
    probeAddr.sin_port = htons(80);
    inet_pton(AF_INET, "8.8.8.8", &probeAddr.sin_addr);
    if (connect(probe, (SOCKADDR*)&probeAddr, sizeof(probeAddr)) == 0) {
        struct sockaddr_in localAddr = { 0 };
#if defined(_WIN32)
        int localLen = sizeof(localAddr);
#else
        socklen_t localLen = sizeof(localAddr);
#endif
        if (getsockname(probe, (SOCKADDR*)&localAddr, &localLen) == 0) {
            inet_ntop(AF_INET, &localAddr.sin_addr, sSelfIp, sizeof(sSelfIp));
        }
    }
    socket_shutdown(probe);
}

/* --- Фаза 9: хелперы global<->local, реле, обнаружение NAT --- */

static u8 p2p_my_global(void) {
    return (u8)gNetworkPlayers[0].globalIndex;
}

/* localIndex по globalIndex: сначала подключённые, затем любой слот. */
static u8 p2p_local_from_global(u8 globalIdx) {
    for (u8 pass = 0; pass < 2; pass++) {
        for (u8 i = 0; i < MAX_PLAYERS; i++) {
            if (gNetworkPlayers[i].globalIndex == globalIdx
                && (pass == 1 || gNetworkPlayers[i].connected || i == 0)) {
                return i;
            }
        }
    }
    return UNKNOWN_LOCAL_INDEX;
}

/* Хеш кода комнаты релея (должен совпадать с tools/p2p_relay.c). */
static u32 p2p_room_hash(const char* code) {
    u32 h = 5381;
    while (code && *code) {
        h = h * 33 + (u32)(unsigned char)*code;
        code++;
    }
    return h;
}

/* Резолв configP2pRelay ("IP[:port]") в sRelayAddr; хосту без кода
 * комнаты генерирует шестизначный. false — реле недоступно. */
static bool p2p_relay_resolve(bool isHost) {
    sRelayConfigured = false;
    sRelaySlot = 0xFF;
    sRelayRoomCode = 0;
    sRelayAddrStr[0] = '\0';
    sRelayRoomStr[0] = '\0';
    memset(sSlotByGlobal, 0xFF, sizeof(sSlotByGlobal));
    if (!configP2pRelay[0]) { return false; }

    struct sockaddr_in6 addr;
    memset(&addr, 0, sizeof(addr));
    if (!p2p_parse_endpoint(configP2pRelay, &addr)) {
        char withPort[MAX_CONFIG_STRING + 16];
        snprintf(withPort, sizeof(withPort), "%s:%d", configP2pRelay, P2P_RELAY_DEFAULT_PORT);
        if (!p2p_parse_endpoint(withPort, &addr)) {
            LOG_ERROR("p2p: cannot resolve relay address '%s'", configP2pRelay);
            return false;
        }
    }
    sRelayAddr = addr;
    {
        char buf[80];
        if (p2p_format_endpoint(&addr, buf, sizeof(buf))) {
            snprintf(sRelayAddrStr, sizeof(sRelayAddrStr), "%s", buf);
        } else {
            snprintf(sRelayAddrStr, sizeof(sRelayAddrStr), "%s", configP2pRelay);
        }
    }
    if (configP2pRoom[0]) {
        snprintf(sRelayRoomStr, sizeof(sRelayRoomStr), "%s", configP2pRoom);
    } else if (isHost) {
        static volatile unsigned char seedAnchor = 0;
        unsigned int seed = (unsigned int)time(NULL) ^ (unsigned int)(uintptr_t)&seedAnchor;
        srand(seed);
        snprintf(sRelayRoomStr, sizeof(sRelayRoomStr), "%06u", (unsigned int)(rand() % 1000000));
        snprintf(configP2pRoom, sizeof(configP2pRoom), "%s", sRelayRoomStr);
    } else {
        LOG_ERROR("p2p: relay configured but no room code");
        return false;
    }
    sRelayRoomCode = p2p_room_hash(sRelayRoomStr);
    sRelayConfigured = true;
    LOG_INFO("p2p: relay %s room %s", sRelayAddrStr, sRelayRoomStr);
    return true;
}

/* JOIN_ROOM на реле (повторяется из update(), пока не придёт ASSIGN). */
static void p2p_relay_send_join(void) {
    u8 msg[5];
    u32 room = sRelayRoomCode;
    memcpy(msg, &room, 4);
    msg[4] = 1; /* RELAY_JOIN_ROOM */
    p2p_socket_send(sSocket, &sRelayAddr, msg, sizeof(msg));
}

void p2p_nat_ensure_detected(void) {
    unsigned int port = configP2pPort ? configP2pPort : DEFAULT_PORT;
    if (p2p_nat_detected_for_port((u16)port)) { return; }
    if (!sSelfIp[0]) { p2p_detect_self_ip(); }
    p2p_nat_detect((u16)port, sSelfIp, INVALID_SOCKET, configP2pUpnp != 0);
}

const char* p2p_detected_endpoint(void) {
    static char endpoint[80] = { 0 };
    const char* ip = p2p_nat_invite_ip();
    if (ip == NULL) { return NULL; }
    unsigned int port = p2p_nat_invite_port();
    if (port == 0) { port = configP2pPort ? configP2pPort : DEFAULT_PORT; }
    if (strchr(ip, ':') != NULL) {
        snprintf(endpoint, sizeof(endpoint), "[%s]:%u", ip, port);
    } else {
        snprintf(endpoint, sizeof(endpoint), "%s:%u", ip, port);
    }
    return endpoint;
}

bool p2p_relay_active(void) {
    return sRelayConfigured;
}

/* --- NetworkSystem callbacks --- */

static bool ns_p2p_initialize(enum NetworkType networkType, UNUSED bool reconnecting) {
    memset(sPeers, 0, sizeof(sPeers));
    memset(&sRxAddr, 0, sizeof(sRxAddr));
    memset(&sHostAddr, 0, sizeof(sHostAddr));
    sHostHasAddr = false;
    sHostPunched = false;
    sHostLocalIndex = UNKNOWN_LOCAL_INDEX;
    sSessionToken = 0;
    sPunchTimer = 0;
    sPunchWarned = false;
    sBoundPort = 0;
    sSelfIp[0] = '\0';
    memset(sUnpunchedFrames, 0, sizeof(sUnpunchedFrames));
    memset(sSlotByGlobal, 0xFF, sizeof(sSlotByGlobal));
    sRelayConfigured = false;
    sRelaySlot = 0xFF;
    sRelayRoomCode = 0;
    sRelayJoinTimer = 0;
    sRelayFailedWarned = false;
    p2p_nat_reset();

    unsigned int port = (networkType == NT_PEER) ? configJoinPort : configP2pPort;
    if (port == 0) { port = DEFAULT_PORT; }

    sSocket = socket_initialize();
    if (sSocket == INVALID_SOCKET) { return false; }

    if (networkType == NT_HOST) {
        int reuse = 1;
        if (setsockopt(sSocket, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse)) < 0) {
            LOG_ERROR("p2p: setsockopt(SO_REUSEADDR) failed");
        }
#ifdef SO_REUSEPORT
        if (setsockopt(sSocket, SOL_SOCKET, SO_REUSEPORT, (const char*)&reuse, sizeof(reuse)) < 0) {
            LOG_ERROR("p2p: setsockopt(SO_REUSEPORT) failed");
        }
#endif
        if (p2p_socket_bind(sSocket, port) != NO_ERROR) {
            LOG_ERROR("p2p: bind returned an error.");
            return false;
        }
        LOG_INFO("p2p: bound to port %u", port);
        sBoundPort = (u16)port;
        p2p_detect_self_ip();
        if (sSelfIp[0]) { LOG_INFO("p2p: self endpoint %s:%u", sSelfIp, port); }

        /* фаза 9: авто-обнаружение NAT (кэш — если панель уже запускала) */
        if (!p2p_nat_detected_for_port((u16)port)) {
            p2p_nat_detect((u16)port, sSelfIp, sSocket, configP2pUpnp != 0);
        }

        /* хост — авторитет сессии: его токен пиры выучат из PUNCH_ACK/JOIN */
        p2p_generate_session_token();

        if (p2p_relay_resolve(true)) {
            p2p_relay_send_join();
        }
    } else if (networkType == NT_PEER) {
        memset(&sHostAddr, 0, sizeof(sHostAddr));
        sHostAddr.sin6_family = AF_INET6;
        sHostAddr.sin6_port = htons((u16)port);
        if (p2p_resolve_host(&sHostAddr)) {
            sHostHasAddr = true;
            LOG_INFO("p2p: host endpoint resolved, port %u", port);
        } else {
            LOG_ERROR("p2p: could not resolve host %s", configJoinIp);
        }

        gNetworkType = NT_PEER;

        if (p2p_relay_resolve(false)) {
            p2p_relay_send_join();
        }
    }

    LOG_INFO("p2p: initialized");

    if (networkType == NT_PEER) {
        network_send_mod_list_request();
    }

    return true;
}

static s64 ns_p2p_get_id(u8 localIndex) {
    if (localIndex >= MAX_PLAYERS) { return 0; }
    return sPeers[localIndex].networkId;
}

static char* ns_p2p_get_id_str(u8 localIndex) {
    static char id_str[INET6_ADDRSTRLEN] = { 0 };
    if (localIndex == 0 && gNetworkType == NT_PEER && sHostHasAddr) {
        if (inet_ntop(AF_INET6, &sHostAddr.sin6_addr, id_str, sizeof(id_str)) == NULL) {
            snprintf(id_str, sizeof(id_str), "???");
        }
        return id_str;
    }
    if (localIndex >= MAX_PLAYERS || !sPeers[localIndex].hasAddr) {
        snprintf(id_str, sizeof(id_str), "???");
        return id_str;
    }
    inet_ntop(AF_INET6, &sPeers[localIndex].addr.sin6_addr, id_str, sizeof(id_str));
    return id_str;
}

static void ns_p2p_save_id(u8 localIndex, s64 networkId) {
    if (localIndex >= MAX_PLAYERS) { return; }
    sPeers[localIndex].networkId = networkId;

    /* Endpoint из sRxAddr привязываем только там, где source-адрес
     * действительно принадлежит этому слоту:
     *  - хост: клиентский слот из его JOIN_REQUEST;
     *  - клиент: слот хоста (NetworkPlayer с типом NPT_HOST).
     * Для peer-слотов клиента пакеты приходят от хоста, и привязка
     * sRxAddr записала бы адрес хоста чужому пиру; их endpoint'ы
     * приходят signaling'ом (PEER_ENDPOINTS/PEER_JOINED, фаза 4) через
     * set_endpoint_str, здесь храним только networkId. */
    bool isHostSlot = (gNetworkType == NT_PEER && gNetworkPlayers[localIndex].type == NPT_HOST);
    bool bindRxAddr = (gNetworkType == NT_HOST) || isHostSlot;
    if (bindRxAddr) {
        static const struct sockaddr_in6 zeroAddr = { 0 };
        if (!p2p_addr_equal(&sRxAddr, &zeroAddr)) {
            p2p_bind_peer(localIndex, &sRxAddr);
            if (isHostSlot) {
                sHostLocalIndex = localIndex;
                if (sHostPunched) {
                    sPeers[localIndex].punched = true;
                    sHostPunched = false;
                }
            }
        }
    }
    LOG_INFO("p2p: saved id for %d", localIndex);
}

static void ns_p2p_clear_id(u8 localIndex) {
    if (localIndex >= MAX_PLAYERS) { return; }
    if (localIndex == sHostLocalIndex) {
        sHostLocalIndex = UNKNOWN_LOCAL_INDEX;
        sHostPunched = false;
    }
    memset(&sPeers[localIndex], 0, sizeof(struct P2PPeer));
    LOG_INFO("p2p: cleared id for %d", localIndex);
}

static void* ns_p2p_dup_addr(u8 localIndex) {
    void* address = malloc(sizeof(struct sockaddr_in6));
    if (address == NULL) { return NULL; }
    if (localIndex < MAX_PLAYERS) {
        memcpy(address, &sPeers[localIndex].addr, sizeof(struct sockaddr_in6));
    } else {
        memset(address, 0, sizeof(struct sockaddr_in6));
    }
    return address;
}

static bool ns_p2p_match_addr(void* addr1, void* addr2) {
    return !memcmp(addr1, addr2, sizeof(struct sockaddr_in6));
}

static char* ns_p2p_get_endpoint_str(u8 localIndex) {
    static char endpoint_str[64] = { 0 };
    if (localIndex < MAX_PLAYERS && sPeers[localIndex].hasAddr) {
        return (char*)p2p_format_endpoint(&sPeers[localIndex].addr, endpoint_str, sizeof(endpoint_str));
    }
    if (localIndex == 0 && gNetworkType == NT_PEER && sHostHasAddr) {
        return (char*)p2p_format_endpoint(&sHostAddr, endpoint_str, sizeof(endpoint_str));
    }
    return NULL;
}

static void ns_p2p_set_endpoint_str(u8 localIndex, const char* endpointStr) {
    struct sockaddr_in6 addr;
    if (localIndex >= MAX_PLAYERS) { return; }
    if (!p2p_parse_endpoint(endpointStr, &addr)) {
        LOG_INFO("p2p: ignoring unparsable endpoint '%s' for %d", endpointStr ? endpointStr : "(null)", localIndex);
        return;
    }
    p2p_bind_peer(localIndex, &addr);
    LOG_INFO("p2p: endpoint for %d via signaling", localIndex);
}

static void ns_p2p_update(void) {
    if (gNetworkType == NT_NONE) { return; }

    /* --- приём: идентифицируем отправителя по таблице endpoint'ов --- */
    do {
        u8 data[PACKET_LENGTH + 24];
        RX_ADDR_SIZE_TYPE rxAddrSize = sizeof(struct sockaddr_in6);
        memset(&sRxAddr, 0, sizeof(sRxAddr));
        int rc = recvfrom(sSocket, (char*)data, sizeof(data), 0, (struct sockaddr*)&sRxAddr, &rxAddrSize);
        if (rc == SOCKET_ERROR) {
            int error = SOCKET_LAST_ERROR;
            if (error != SOCKET_EWOULDBLOCK && error != SOCKET_ECONNRESET) {
                LOG_ERROR("p2p: recvfrom failed with error %d", SOCKET_LAST_ERROR);
            }
            break;
        }
        u16 dataLength = (u16)rc;
        SOFT_ASSERT(dataLength < PACKET_LENGTH + 24);

        /* фаза 9: трафик через standalone-реле (источник — адрес релея) */
        if (sRelayConfigured && p2p_addr_equal(&sRxAddr, &sRelayAddr)) {
            if (dataLength >= 5) {
                u32 room;
                memcpy(&room, data, 4);
                if (room == sRelayRoomCode) {
                    if (data[4] == 2 && dataLength >= 6) {
                        /* ASSIGN: реле назначило нам слот */
                        if (sRelaySlot == 0xFF) {
                            sRelaySlot = data[5];
                            LOG_INFO("p2p: relay slot %d assigned", sRelaySlot);
                        }
                        continue;
                    }
                    if (data[4] == 4 && dataLength >= 8 && data[6] == P2P_RELAY_MARKER) {
                        /* FROM: [room][opt][srcSlot][0xF2][srcGlobal][packet] */
                        u8 srcGlobal = data[7];
                        u8 senderLocal = p2p_local_from_global(srcGlobal);
                        if (senderLocal == UNKNOWN_LOCAL_INDEX) { continue; }
                        sSlotByGlobal[srcGlobal] = data[5];
                        /* после вступления в сессию отсекаем broadcast-копии
                         * чужих пакетов (destGlobalId в заголовке пакета) */
                        if (sSessionToken != 0 && dataLength >= 13
                            && data[12] != p2p_my_global()) { continue; }
                        void* rxPtr = NULL;
                        if (sPeers[senderLocal].hasAddr) {
                            /* валидация endpoint'а в packet_receive ждёт
                             * привязанный адрес отправителя, а не релея */
                            sRxAddr = sPeers[senderLocal].addr;
                            rxPtr = &sRxAddr;
                        }
                        network_receive(senderLocal, rxPtr, data + 8, (u16)(dataLength - 8));
                        continue;
                    }
                }
            }
            continue; /* чужая комната или мусор с адреса релея */
        }

        /* фаза 9: конверт через хоста (peer -> host -> peer) */
        if (dataLength >= 2 && data[0] == P2P_VIAHOST_MARKER) {
            if (gNetworkType == NT_HOST) {
                /* мы хост: пересылаем пиру-адресату как есть (конверт цел) */
                if (dataLength >= 7) {
                    u8 srcGlobal = data[1];
                    u8 destGlobal = data[6]; /* конверт(2) + destGlobalId пакета (offset 4) */
                    u8 srcLocal = p2p_local_from_global(srcGlobal);
                    u8 destLocal = p2p_local_from_global(destGlobal);
                    if (srcLocal != UNKNOWN_LOCAL_INDEX && destLocal != UNKNOWN_LOCAL_INDEX
                        && destLocal != srcLocal && sPeers[destLocal].hasAddr
                        && gNetworkPlayers[srcLocal].connected
                        && gNetworkPlayers[destLocal].connected) {
                        p2p_socket_send(sSocket, &sPeers[destLocal].addr, data, dataLength);
                    }
                }
                continue;
            }
            /* мы пир: хост переслал нам пакет другого пира */
            {
                u8 srcGlobal = data[1];
                u8 senderLocal = p2p_local_from_global(srcGlobal);
                if (senderLocal == UNKNOWN_LOCAL_INDEX) { continue; }
                if (sSessionToken != 0 && dataLength >= 7 && data[6] != p2p_my_global()) { continue; }
                void* rxPtr = NULL;
                if (sPeers[senderLocal].hasAddr) {
                    sRxAddr = sPeers[senderLocal].addr;
                    rxPtr = &sRxAddr;
                }
                network_receive(senderLocal, rxPtr, data + 2, (u16)(dataLength - 2));
                continue;
            }
        }

        u8 localIndex = p2p_local_index_from_endpoint(&sRxAddr);
        if (localIndex != UNKNOWN_LOCAL_INDEX) {
            /* endpoint слота актуален (source совпал по построению) */
            sPeers[localIndex].addr = sRxAddr;
            sPeers[localIndex].hasAddr = true;
        }
        /* UNKNOWN: либо хост до привязки его слота (пакеты от него пройдут
         * только по allowlist'у packet_receive), либо ещё не знакомый пир
         * (его JOIN_REQUEST на хосте синхронно привяжется через save_id). */

        network_receive(localIndex, &sRxAddr, data, dataLength);
    } while (true);

    /* фаза 9: счётчик времени без punch'а (для реле через хоста) */
    for (u8 i = 1; i < MAX_PLAYERS; i++) {
        if (sPeers[i].hasAddr && !sPeers[i].punched && gNetworkPlayers[i].connected) {
            sUnpunchedFrames[i]++;
        } else {
            sUnpunchedFrames[i] = 0;
        }
    }

    /* фаза 9: реле ещё не назначило слот — повторяем JOIN_ROOM */
    if (sRelayConfigured && sRelaySlot == 0xFF) {
        sRelayJoinTimer++;
        if ((sRelayJoinTimer % 30) == 0) {
            p2p_relay_send_join();
        }
        if (sRelayJoinTimer > 60 * 10 && !sRelayFailedWarned) {
            sRelayFailedWarned = true;
            LOG_ERROR("p2p: relay did not assign a slot in 10s, falling back to direct");
            sRelayConfigured = false;
            djui_popup_create("P2P relay unreachable, falling back to direct connection.", 3);
        }
    }

    /* --- hole-punching: периодические PUNCH неподбитым пирам --- */
    sPunchTimer++;
    if ((sPunchTimer % P2P_PUNCH_INTERVAL_FRAMES) == 0) {
        if (gNetworkType == NT_PEER) {
            /* хост: до привязки слота punch идёт по sHostAddr (localIndex 0),
             * после — по слоту хоста */
            if (sHostLocalIndex != UNKNOWN_LOCAL_INDEX) {
                if (sPeers[sHostLocalIndex].hasAddr && !sPeers[sHostLocalIndex].punched) {
                    network_send_punch(sHostLocalIndex);
                }
            } else if (sHostHasAddr && !sHostPunched) {
                network_send_punch(0);
            }
        }
        /* все подключённые пиры с известным endpoint'ом (фаза 4:
         * endpoint'ы раздаёт хост signaling'ом, punch — здесь) */
        for (u8 i = 1; i < MAX_PLAYERS; i++) {
            if (sPeers[i].hasAddr && !sPeers[i].punched
                && gNetworkPlayers[i].connected
                && gNetworkPlayers[i].type != NPT_LOCAL) {
                network_send_punch(i);
            }
        }
    }

    if (gNetworkType == NT_PEER && !p2p_host_punched()) {
        if (sPunchTimer > P2P_PUNCH_WARN_FRAMES && !sPunchWarned) {
            sPunchWarned = true;
            djui_popup_create("P2P: could not reach host (strict NAT or blocked port).\nTry port forwarding or another network.", 3);
        }
    } else {
        sPunchWarned = false;
    }
}

static int ns_p2p_send(u8 localIndex, void* address, u8* data, u16 dataLength) {
    if (sSocket == INVALID_SOCKET) { return SOCKET_ERROR; }
    if (localIndex >= MAX_PLAYERS && localIndex != UNKNOWN_LOCAL_INDEX) { return SOCKET_ERROR; }
    /* UNKNOWN_LOCAL_INDEX — алиас слота 0: пре-биндовый хост на клиенте
     * (роут на sHostAddr) / последний отправитель на хосте */
    bool isZeroSlot = (localIndex == 0 || localIndex == UNKNOWN_LOCAL_INDEX);
    if (dataLength == 0) { return NO_ERROR; }

    /* фаза 9: реле активно — весь трафик конвертом через реле.
     * destSlot берём из заголовка пакета (destGlobalId); не знаем — broadcast
     * (0xFF), получатели отфильтруют по destGlobalId после вступления. */
    if (sRelayConfigured) {
        if (sRelaySlot == 0xFF || dataLength < 5) {
            return NO_ERROR; /* слот ещё не получен: reliable-ретрансмит позже */
        }
        u8 destSlot = sSlotByGlobal[data[4]];
        u8 buf[PACKET_LENGTH + 24];
        u32 room = sRelayRoomCode;
        memcpy(buf, &room, 4);
        buf[4] = 3; /* RELAY_DATA */
        buf[5] = destSlot;
        buf[6] = P2P_RELAY_MARKER;
        buf[7] = p2p_my_global();
        memcpy(buf + 8, data, dataLength);
        return p2p_socket_send(sSocket, &sRelayAddr, buf, (u16)(dataLength + 8));
    }

    /* punch-пакеты идут всегда: именно ими punched и устанавливается */
    bool isPunch = (data[0] == PACKET_P2P_PUNCH || data[0] == PACKET_P2P_PUNCH_ACK);
    /* хост на клиенте не гейтится: JOIN_REQUEST должен уйти до punch'а */
    bool toHost = isZeroSlot
        || (sHostLocalIndex != UNKNOWN_LOCAL_INDEX && localIndex == sHostLocalIndex);

    const struct sockaddr_in6* dest = NULL;
    if (address != NULL) {
        dest = (const struct sockaddr_in6*)address;
    } else if (localIndex < MAX_PLAYERS && sPeers[localIndex].hasAddr) {
        dest = &sPeers[localIndex].addr;
    } else if (isZeroSlot && gNetworkType == NT_PEER && sHostHasAddr) {
        dest = &sHostAddr;
    } else if (isZeroSlot && gNetworkType == NT_HOST) {
        /* kick неизвестному джойнеру (EKT_FULL_PARTY): endpoint'а слота ещё
         * нет, цель — отправитель последнего пакета (синхронный контекст) */
        static const struct sockaddr_in6 zeroAddr = { 0 };
        if (!p2p_addr_equal(&sRxAddr, &zeroAddr)) { dest = &sRxAddr; }
    }
    if (dest == NULL) {
        LOG_INFO("p2p: dropping packet type %d, no endpoint for localIndex %d", data[0], localIndex);
        return NO_ERROR;
    }

    /* Игровой трафик неподбитому пиру напрями не шлём. Фаза 9: если пир
     * подключён, а punch не пробился за ~2 с — релеим конвертом через хоста
     * (peer -> host -> peer) вместо дропа; punch продолжается фоном.
     * Слот хоста у клиента исключён (см. выше). */
    if (!isPunch && !toHost && (localIndex >= MAX_PLAYERS || !sPeers[localIndex].punched)) {
        if (gNetworkType == NT_PEER && localIndex < MAX_PLAYERS
            && sPeers[localIndex].hasAddr && gNetworkPlayers[localIndex].connected
            && sUnpunchedFrames[localIndex] >= P2P_VIAHOST_AFTER_FRAMES
            && dataLength >= 5) {
            const struct sockaddr_in6* hostAddr = NULL;
            if (sHostLocalIndex != UNKNOWN_LOCAL_INDEX && sPeers[sHostLocalIndex].hasAddr) {
                hostAddr = &sPeers[sHostLocalIndex].addr;
            } else if (sHostHasAddr) {
                hostAddr = &sHostAddr;
            }
            if (hostAddr != NULL) {
                u8 buf[PACKET_LENGTH + 24];
                buf[0] = P2P_VIAHOST_MARKER;
                buf[1] = p2p_my_global();
                memcpy(buf + 2, data, dataLength);
                return p2p_socket_send(sSocket, hostAddr, buf, (u16)(dataLength + 2));
            }
        }
        LOG_INFO("p2p: dropping packet type %d to unpunched peer %d", data[0], localIndex);
        return NO_ERROR;
    }

    int rc = p2p_socket_send(sSocket, dest, data, dataLength);
    if (rc) {
        LOG_ERROR("p2p: send failed, localIndex: %d, packetType: %d, dataLength: %d", localIndex, data[0], dataLength);
    }
    return rc;
}

static void ns_p2p_get_lobby_id(char* destination, u32 destLength) {
    snprintf(destination, destLength, "%s", "p2p");
}

static void ns_p2p_get_lobby_secret(char* destination, u32 destLength) {
    // P2P phase 6: инвайт — "p2p:<ip>:<port>" (парсится в discord_activity.c).
    // Фаза 9: приоритет — реле, ручной публичный IP, авто-обнаружение, LAN-IP.
    if (sRelayConfigured && sRelayRoomStr[0]) {
        snprintf(destination, destLength, "p2p-relay:%s:%s", sRelayAddrStr, sRelayRoomStr);
        return;
    }
    if (gNetworkType == NT_HOST) {
        unsigned int boundPort = sBoundPort ? sBoundPort : configP2pPort;
        if (boundPort == 0) { boundPort = DEFAULT_PORT; }
        const char* detected = p2p_detected_endpoint();
        if (configP2pPublicIp[0]) {
            snprintf(destination, destLength, "p2p:%s:%u", configP2pPublicIp, boundPort);
        } else if (detected != NULL) {
            snprintf(destination, destLength, "p2p:%s", detected);
        } else {
            snprintf(destination, destLength, "p2p:%s:%u", sSelfIp, boundPort);
        }
    } else if (gNetworkType == NT_PEER) {
        snprintf(destination, destLength, "p2p:%s:%u", configJoinIp, configJoinPort ? configJoinPort : DEFAULT_PORT);
    } else {
        snprintf(destination, destLength, "%s", "");
    }
}

static void ns_p2p_shutdown(UNUSED bool reconnecting) {
    socket_shutdown(sSocket);
    sSocket = INVALID_SOCKET;
    memset(sPeers, 0, sizeof(sPeers));
    memset(&sRxAddr, 0, sizeof(sRxAddr));
    memset(&sHostAddr, 0, sizeof(sHostAddr));
    sHostHasAddr = false;
    sHostPunched = false;
    sHostLocalIndex = UNKNOWN_LOCAL_INDEX;
    sSessionToken = 0;
    sPunchTimer = 0;
    sPunchWarned = false;
    sRelayConfigured = false;
    sRelaySlot = 0xFF;
    p2p_nat_reset();
    LOG_INFO("p2p: shutdown");
}

struct NetworkSystem gNetworkSystemP2p = {
    .initialize       = ns_p2p_initialize,
    .get_id           = ns_p2p_get_id,
    .get_id_str       = ns_p2p_get_id_str,
    .save_id          = ns_p2p_save_id,
    .clear_id         = ns_p2p_clear_id,
    .dup_addr         = ns_p2p_dup_addr,
    .match_addr       = ns_p2p_match_addr,
    .get_endpoint_str = ns_p2p_get_endpoint_str,
    .set_endpoint_str = ns_p2p_set_endpoint_str,
    .update           = ns_p2p_update,
    .send             = ns_p2p_send,
    .get_lobby_id     = ns_p2p_get_lobby_id,
    .get_lobby_secret = ns_p2p_get_lobby_secret,
    .shutdown         = ns_p2p_shutdown,
    .name             = "P2P",
};

/* --- API для packet_p2p.c / packet_join.c --- */

u64 p2p_punch_token(UNUSED u8 localIndex) {
    /* у хоста — его sessionToken; у пира — выученный (0 до первого ACK/JOIN).
     * Хост принимает token==0 от привязанного endpoint'а (learning flow),
     * остальные роли требуют совпадения с sessionToken. */
    return sSessionToken;
}

u64 p2p_ack_token(UNUSED u8 localIndex) {
    return sSessionToken;
}

u64 p2p_session_token(void) {
    return sSessionToken;
}

void p2p_promote_to_host(void) {
    /* P2P phase 8: this peer won the host election. Like a fresh host
     * in initialize(): own session token (peers learn it from the
     * migration announcement), no host-route state of our own. */
    p2p_generate_session_token();
    sHostLocalIndex = UNKNOWN_LOCAL_INDEX;
    sHostPunched = false;
    sHostHasAddr = false;
    memset(&sHostAddr, 0, sizeof(sHostAddr));

    /* The invite string (get_lobby_secret, NT_HOST branch) must point at
     * our real endpoint: our socket was bound ephemerally as a peer, so
     * read the actual port back and re-detect the LAN IP. */
    struct sockaddr_in6 boundAddr;
    memset(&boundAddr, 0, sizeof(boundAddr));
#if defined(_WIN32)
    int boundLen = sizeof(boundAddr);
#else
    socklen_t boundLen = sizeof(boundAddr);
#endif
    if (getsockname(sSocket, (SOCKADDR*)&boundAddr, &boundLen) == 0 && boundAddr.sin6_port != 0) {
        sBoundPort = ntohs(boundAddr.sin6_port);
    }
    p2p_detect_self_ip();
    if (sSelfIp[0]) { LOG_INFO("p2p: promoted self endpoint %s:%u", sSelfIp, sBoundPort); }
    LOG_INFO("p2p: promoted to host, session token regenerated");
}

void p2p_accept_new_host(u8 localIndex, u64 token) {
    if (localIndex >= MAX_PLAYERS) { return; }
    sHostLocalIndex = localIndex;
    /* Move the pre-bind host address onto the new host so zero-slot
     * routes and get_id_str(0) stop showing the dead host. */
    if (sPeers[localIndex].hasAddr) {
        sHostAddr = sPeers[localIndex].addr;
        sHostHasAddr = true;
    }
    if (token != 0) { sSessionToken = token; }
    LOG_INFO("p2p: accepted new host at local %d, session token rotated", localIndex);
}

void p2p_set_session_token(u64 token) {
    if (token == 0) { return; }
    if (sSessionToken == 0) {
        sSessionToken = token;
        LOG_INFO("p2p: learned session token from host JOIN");
    } else if (sSessionToken != token) {
        /* хост не должен менять токен посреди сессии; игнорируем чужой,
         * он в JOIN не от нашего хоста быть не может (endpoint проверен) */
        LOG_INFO("p2p: JOIN session token mismatch, keeping ours");
    }
}

bool p2p_on_punch_received(u8 localIndex, u64 token) {
    if (gNetworkType == NT_HOST) {
        if (localIndex >= MAX_PLAYERS) { return false; }
        /* отправитель — клиент; endpoint уже привязан (save_id в JOIN),
         * иначе localIndex был бы UNKNOWN и пакет сюда не дошёл бы.
         * token==0 — пир ещё не выучил наш токен: learning flow, отвечаем ACK. */
        if (token != 0 && token != sSessionToken) {
            LOG_INFO("p2p: punch from %d with bad token, ignoring", localIndex);
            return false;
        }
        if (!sPeers[localIndex].punched) {
            LOG_INFO("p2p: peer %d punched (host side)", localIndex);
        }
        sPeers[localIndex].punched = true;
        return true;
    }

    /* пир-роль: отправитель — хост или другой пир */
    bool fromHost = p2p_sender_is_host(localIndex);
    if (token == 0) { return false; }
    if (sSessionToken == 0) {
        /* токен ещё не выучен: принимаем только от хоста и запоминаем —
         * хост в этой фазе единственный, кому пир доверяет без сессии */
        if (!fromHost) { return false; }
    } else if (token != sSessionToken) {
        LOG_INFO("p2p: punch from %d with bad token, ignoring", localIndex);
        return false;
    }
    sSessionToken = token;
    if (!p2p_is_punched(localIndex)) {
        LOG_INFO("p2p: peer %d punched (peer side)", localIndex);
    }
    if (localIndex < MAX_PLAYERS) {
        sPeers[localIndex].punched = true;
    } else {
        /* UNKNOWN — только хост до привязки его слота */
        sHostPunched = true;
    }
    return true;
}

void p2p_on_punch_ack_received(u8 localIndex, u64 token) {
    if (gNetworkType == NT_HOST) {
        if (localIndex >= MAX_PLAYERS) { return; }
        if (token != 0 && token != sSessionToken) {
            LOG_INFO("p2p: punch ack from %d with bad token, ignoring", localIndex);
            return;
        }
    } else {
        if (token == 0) { return; }
        if (sSessionToken == 0) {
            /* learning-путь клиента: токен хоста из его ACK */
            sSessionToken = token;
        } else if (token != sSessionToken) {
            LOG_INFO("p2p: punch ack from %d with bad token, ignoring", localIndex);
            return;
        }
    }

    if (localIndex < MAX_PLAYERS) {
        if (!sPeers[localIndex].punched) {
            LOG_INFO("p2p: peer %d punched via ack", localIndex);
        }
        sPeers[localIndex].punched = true;
        if (localIndex == sHostLocalIndex) { sHostPunched = false; }
    } else {
        /* UNKNOWN — ACK хоста до привязки его слота */
        LOG_INFO("p2p: host punched via ack (pre-bind)");
        sHostPunched = true;
    }
}

bool p2p_is_punched(u8 localIndex) {
    if (localIndex == UNKNOWN_LOCAL_INDEX) { return false; }
    if (localIndex >= MAX_PLAYERS) { return false; }
    if (localIndex == 0 && gNetworkType == NT_PEER) {
        return p2p_host_punched();
    }
    return sPeers[localIndex].punched;
}

u8 p2p_local_index_from_endpoint(const void* addr) {
    const struct sockaddr_in6* endpoint = (const struct sockaddr_in6*)addr;
    for (u8 i = 0; i < MAX_PLAYERS; i++) {
        if (sPeers[i].hasAddr && p2p_addr_equal(&sPeers[i].addr, endpoint)) {
            return i;
        }
    }
    return UNKNOWN_LOCAL_INDEX;
}

void p2p_set_peer_endpoint(u8 localIndex, const void* addr) {
    if (localIndex >= MAX_PLAYERS || addr == NULL) { return; }
    p2p_bind_peer(localIndex, (const struct sockaddr_in6*)addr);
}
