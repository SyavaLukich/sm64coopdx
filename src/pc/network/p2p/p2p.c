#include "p2p.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../socket/socket.h"
#include "pc/configfile.h"
#include "pc/debuglog.h"
#include "pc/djui/djui_popup.h"

/* P2P-транспорт: NS_P2P. См. p2p.h и docs/p2p_plan.md (фаза 2).
 * Переиспользует только платформные socket_initialize/socket_shutdown
 * (socket_linux.c / socket_windows.c); сам является полноценной заменой
 * socket-транспорта (удаление последнего — фаза 7).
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
static u64 sSessionToken = 0;
static u32 sPunchTimer = 0;
static bool sPunchWarned = false;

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
    }
    peer->addr = *addr;
    peer->hasAddr = true;
}

static void p2p_generate_session_token(void) {
    srand((unsigned int)time(NULL));
    do {
        sSessionToken = ((u64)(u32)rand() << 48)
                      ^ ((u64)(u32)rand() << 32)
                      ^ ((u64)(u32)rand() << 16)
                      ^ ((u64)(u32)rand())
                      ^ ((u64)(u32)time(NULL) << 32);
    } while (sSessionToken == 0);
}

/* Resolves configJoinIp into a sockaddr_in6 (IPv4 — в IPv6-mapped форму,
 * как resolve_domain() в socket-транспорте). Порт проставляет вызывающий. */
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

    bool found = false;
    for (struct addrinfo* i = result; i != NULL && !found; i = i->ai_next) {
        if (i->ai_addr->sa_family == AF_INET6) {
            struct sockaddr_in6* p = (struct sockaddr_in6*)i->ai_addr;
            memcpy(&addr->sin6_addr, &p->sin6_addr, sizeof(struct in6_addr));
            found = true;
        } else if (i->ai_addr->sa_family == AF_INET) {
            struct sockaddr_in6 mapped;
            struct sockaddr_in* p = (struct sockaddr_in*)i->ai_addr;
            memset(&mapped, 0, sizeof(mapped));
            mapped.sin6_addr.s6_addr[10] = 0xff;
            mapped.sin6_addr.s6_addr[11] = 0xff;
            memcpy(&mapped.sin6_addr.s6_addr[12], &p->sin_addr, sizeof(p->sin_addr));
            memcpy(&addr->sin6_addr, &mapped.sin6_addr, sizeof(struct in6_addr));
            found = true;
        }
    }
    freeaddrinfo(result);
    if (!found) { LOG_ERROR("p2p: no usable address for %s", configJoinIp); }
    return found;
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

/* --- NetworkSystem callbacks --- */

static bool ns_p2p_initialize(enum NetworkType networkType, UNUSED bool reconnecting) {
    memset(sPeers, 0, sizeof(sPeers));
    memset(&sRxAddr, 0, sizeof(sRxAddr));
    sSessionToken = 0;
    sPunchTimer = 0;
    sPunchWarned = false;

    unsigned int port = (networkType == NT_CLIENT) ? configJoinPort : configHostPort;
    if (port == 0) { port = DEFAULT_PORT; }

    sSocket = socket_initialize();
    if (sSocket == INVALID_SOCKET) { return false; }

    if (networkType == NT_SERVER) {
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

        /* хост — авторитет сессии: его токен пиры выучат из PUNCH_ACK */
        p2p_generate_session_token();
    } else if (networkType == NT_CLIENT) {
        struct sockaddr_in6 addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin6_family = AF_INET6;
        addr.sin6_port = htons((u16)port);
        if (p2p_resolve_host(&addr)) {
            p2p_bind_peer(0, &addr);
            LOG_INFO("p2p: host endpoint resolved, port %u", port);
        } else {
            LOG_ERROR("p2p: could not resolve host %s", configJoinIp);
        }

        gNetworkType = NT_CLIENT;
    }

    LOG_INFO("p2p: initialized");

    if (networkType == NT_CLIENT) {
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
     *  - клиент: слот хоста (0) — source пакетов хоста.
     * Для peer-слотов клиента пакеты приходят от хоста, и привязка
     * sRxAddr записала бы адрес хоста чужому пиру; их endpoint'ы
     * привяжет signaling фазы 4, здесь храним только networkId. */
    bool bindRxAddr = (gNetworkType == NT_SERVER) || (localIndex == 0);
    if (bindRxAddr) {
        static const struct sockaddr_in6 zeroAddr = { 0 };
        if (!p2p_addr_equal(&sRxAddr, &zeroAddr)) {
            p2p_bind_peer(localIndex, &sRxAddr);
        }
    }
    LOG_INFO("p2p: saved id for %d", localIndex);
}

static void ns_p2p_clear_id(u8 localIndex) {
    if (localIndex == 0 || localIndex >= MAX_PLAYERS) { return; }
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

static void ns_p2p_update(void) {
    if (gNetworkType == NT_NONE) { return; }

    /* --- приём: идентифицируем отправителя по таблице endpoint'ов --- */
    do {
        u8 data[PACKET_LENGTH + 1];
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
        SOFT_ASSERT(dataLength < PACKET_LENGTH);

        u8 localIndex = p2p_local_index_from_endpoint(&sRxAddr);
        if (localIndex != UNKNOWN_LOCAL_INDEX) {
            /* endpoint слота актуален (source совпал по построению) */
            sPeers[localIndex].addr = sRxAddr;
            sPeers[localIndex].hasAddr = true;
        }
        /* UNKNOWN: хост ещё не знает этого пира (его JOIN_REQUEST обработается
         * синхронно в network_receive и привяжет endpoint через save_id);
         * у клиента неизвестный источник — пакет отсечёт packet_receive. */

        network_receive(localIndex, &sRxAddr, data, dataLength);
    } while (true);

    /* --- hole-punching: периодические PUNCH неподбитым пирам --- */
    sPunchTimer++;
    if ((sPunchTimer % P2P_PUNCH_INTERVAL_FRAMES) == 0) {
        if (gNetworkType == NT_CLIENT) {
            if (sPeers[0].hasAddr && !sPeers[0].punched) {
                network_send_punch(0);
            }
        } else if (gNetworkType == NT_SERVER) {
            for (u8 i = 1; i < MAX_PLAYERS; i++) {
                if (sPeers[i].hasAddr && !sPeers[i].punched
                    && gNetworkPlayers[i].connected
                    && gNetworkPlayers[i].type == NPT_CLIENT) {
                    network_send_punch(i);
                }
            }
        }
    }

    if (gNetworkType == NT_CLIENT && !sPeers[0].punched) {
        if (sPunchTimer > P2P_PUNCH_WARN_FRAMES && !sPunchWarned) {
            sPunchWarned = true;
            djui_popup_create("P2P: could not reach host (strict NAT or blocked port).\nTry port forwarding or another network.", 3);
        }
    } else {
        sPunchWarned = false;
    }
}

static int ns_p2p_send(u8 localIndex, void* address, u8* data, u16 dataLength) {
    if (sSocket == INVALID_SOCKET || localIndex >= MAX_PLAYERS) { return SOCKET_ERROR; }
    if (dataLength == 0) { return NO_ERROR; }

    /* punch-пакеты идут всегда: именно ими punched и устанавливается */
    bool isPunch = (data[0] == PACKET_P2P_PUNCH || data[0] == PACKET_P2P_PUNCH_ACK);

    const struct sockaddr_in6* dest = NULL;
    if (address != NULL) {
        dest = (const struct sockaddr_in6*)address;
    } else if (sPeers[localIndex].hasAddr) {
        dest = &sPeers[localIndex].addr;
    } else {
        LOG_INFO("p2p: dropping packet type %d, no endpoint for localIndex %d", data[0], localIndex);
        return NO_ERROR;
    }

    /* Игровой трафик неподбитому пиру не шлём: хост→пир до punch'а всё равно
     * не дойдёт сквозь NAT, а reliable-уровень и ретрансмит JOIN_REQUEST
     * закроют старт. Слот 0 у клиента (хост) исключён: его endpoint известен
     * из конфига, и JOIN_REQUEST должен уйти до любого punch'а. */
    if (!isPunch && localIndex != 0 && !sPeers[localIndex].punched) {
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
    snprintf(destination, destLength, "%s", ""); // TODO: фаза 6 (UI/конфиг)
}

static void ns_p2p_get_lobby_secret(char* destination, u32 destLength) {
    snprintf(destination, destLength, "%s", ""); // TODO: фаза 6 (UI/конфиг)
}

static void ns_p2p_shutdown(UNUSED bool reconnecting) {
    socket_shutdown(sSocket);
    sSocket = INVALID_SOCKET;
    memset(sPeers, 0, sizeof(sPeers));
    memset(&sRxAddr, 0, sizeof(sRxAddr));
    sSessionToken = 0;
    sPunchTimer = 0;
    sPunchWarned = false;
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
    .update           = ns_p2p_update,
    .send             = ns_p2p_send,
    .get_lobby_id     = ns_p2p_get_lobby_id,
    .get_lobby_secret = ns_p2p_get_lobby_secret,
    .shutdown         = ns_p2p_shutdown,
    .requireServerBroadcast = false, // DEPRECATED-поле: mesh шлёт пир↔пир (фаза 1)
    .name             = "P2P",
};

/* --- API для packet_p2p.c --- */

u64 p2p_punch_token(UNUSED u8 localIndex) {
    /* у хоста — его sessionToken; у пира — выученный (0 до первого ACK).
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

bool p2p_on_punch_received(u8 localIndex, u64 token) {
    if (localIndex >= MAX_PLAYERS) { return false; }

    if (gNetworkType == NT_SERVER) {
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

    /* пир-роль: отправитель — хост (0) или другой пир */
    if (token == 0) { return false; }
    if (sSessionToken == 0) {
        /* токен ещё не выучен: принимаем только от хоста и запоминаем —
         * хост в этой фазе единственный, кому пир доверяет без сессии */
        if (localIndex != 0) { return false; }
    } else if (token != sSessionToken) {
        LOG_INFO("p2p: punch from %d with bad token, ignoring", localIndex);
        return false;
    }
    sSessionToken = token;
    if (!sPeers[localIndex].punched) {
        LOG_INFO("p2p: peer %d punched (peer side)", localIndex);
    }
    sPeers[localIndex].punched = true;
    return true;
}

void p2p_on_punch_ack_received(u8 localIndex, u64 token) {
    if (localIndex >= MAX_PLAYERS) { return; }

    if (gNetworkType == NT_SERVER) {
        if (token != 0 && token != sSessionToken) {
            LOG_INFO("p2p: punch ack from %d with bad token, ignoring", localIndex);
            return;
        }
    } else {
        if (token == 0) { return; }
        if (sSessionToken == 0) {
            /* главный learning-путь клиента: токен хоста из его ACK */
            sSessionToken = token;
        } else if (token != sSessionToken) {
            LOG_INFO("p2p: punch ack from %d with bad token, ignoring", localIndex);
            return;
        }
    }

    if (!sPeers[localIndex].punched) {
        LOG_INFO("p2p: peer %d punched via ack", localIndex);
    }
    sPeers[localIndex].punched = true;
}

bool p2p_is_punched(u8 localIndex) {
    if (localIndex >= MAX_PLAYERS) { return false; }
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
