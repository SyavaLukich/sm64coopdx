/* harness_p2p — интеграционный тест NS_P2P-транспорта (фаза 2) на loopback.
 *
 * Два процесса (fork): "хост" (NT_HOST, bind на порт) и "пир"
 * (NT_PEER, endpoint хоста из configJoinIp/configJoinPort). Игра не
 * линкуется: packet-layer и network_send_to — минимальные стабы, но
 * транспорт (p2p.c), punch-пакеты (packet_p2p.c) и платформенный сокет
 * (socket_linux.c) — настоящие, с реальным UDP по 127.0.0.1.
 * JOIN симулируется fake-пакетом типа 42: стаб network_receive на хосте
 * делает то же, что packet_join + network_player_connected в игре —
 * save_id(1) по source-адресу пакета.
 *
 * Проверяется:
 *  - хост привязывает endpoint пира через save_id (source JOIN);
 *  - игровой пакет неподбитому пиру транспорт дропает (gate в send);
 *  - PUNCH/PUNCH_ACK пробивают обе стороны, пир выучивает sessionToken хоста;
 *  - после punch'а игровой пакет проходит, до punch'а — нет.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include "pc/network/network.h"
#include "pc/network/network_player.h"
#include "pc/network/p2p/p2p.h"

/* network_player.h объявляет массив без размера — повторное объявление
 * с размером легально (как в harness_common.h). */
extern struct NetworkPlayer gNetworkPlayers[MAX_PLAYERS];

/* --- глобалы игры (стабы) --- */
enum NetworkType gNetworkType = NT_NONE;
struct NetworkPlayer gNetworkPlayers[MAX_PLAYERS];
unsigned int configP2pPort = 0;
char configP2pPublicIp[MAX_CONFIG_STRING] = "";
char configP2pRelay[MAX_CONFIG_STRING] = "";
char configP2pRoom[MAX_CONFIG_STRING] = "";
unsigned int configP2pUpnp = 0; /* харнессам UPnP не нужен (STUN всё равно не достучится) */
char configLastInvite[MAX_CONFIG_STRING] = "";
unsigned int configJoinPort = 0;
char configJoinIp[MAX_CONFIG_STRING] = "";

static int sChecks = 0;
static int sFailures = 0;
#define CHECK(cond, msg) do { \
    sChecks++; \
    if (!(cond)) { sFailures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg)); } \
} while (0)

/* fake-типы пакетов поверх настоящих: 42 = "join-запрос", 99 = "игровой" */
#define FAKE_PACKET_JOIN 42
#define FAKE_PACKET_GAME 99
#define FAKE_PACKET_JOIN_DONE 43 /* "JOIN обработан": создать хост-пиpa + save_id */

static int sJoinRx = 0;
static int sGameRx = 0;
static int sEarlyGameRx = 0; /* игровой пакет пришёл ДО punch'а (gate сломан) */
static int sUnknownGameRx = 0; /* игровой пришёл с UNKNOWN (хост до привязки слота; в игре его дропнет packet_receive) */
static int sJoinSimDone = 0;
static int sPopupCount = 0;

/* --- минимальная packet-реализация поверх buffer (совместима сама с собой) --- */
void packet_init(struct Packet* packet, enum PacketType packetType, UNUSED bool reliable, UNUSED enum PacketLevelMatchType levelAreaMustMatch) {
    memset(packet, 0, sizeof(*packet));
    packet->packetType = packetType;
    packet->cursor = 0;
    packet_write(packet, &packetType, sizeof(u8));
}

void packet_write(struct Packet* packet, void* data, u16 length) {
    memcpy(packet->buffer + packet->cursor, data, length);
    packet->cursor += length;
    packet->dataLength = packet->cursor;
}

void packet_read(struct Packet* packet, void* data, u16 length) {
    memcpy(data, packet->buffer + packet->cursor, length);
    packet->cursor += length;
}

void network_send_to(u8 localIndex, struct Packet* p) {
    gNetworkSystemP2p.send(localIndex, NULL, p->buffer, p->cursor);
}

void network_send_mod_list_request(void) { }

void djui_popup_create(UNUSED const char* message, UNUSED int lines) {
    sPopupCount++;
}

/* --- приём: роутинг в настоящие punch-обработчики + симуляция join --- */
void network_receive(u8 localIndex, UNUSED void* addr, u8* data, u16 dataLength) {
    if (dataLength == 0) { return; }

    struct Packet p;
    memset(&p, 0, sizeof(p));
    p.localIndex = localIndex;
    p.cursor = 1; /* type byte уже "съеден" packet_init на отправляющей стороне */
    memcpy(p.buffer, data, dataLength);

    switch (data[0]) {
        case FAKE_PACKET_JOIN:
            sJoinRx++;
            if (gNetworkType == NT_HOST && localIndex == UNKNOWN_LOCAL_INDEX) {
                /* как packet_join: хост назначает слот и привязывает endpoint */
                gNetworkSystemP2p.save_id(1, 4242);
                gNetworkPlayers[1].connected = true;
                gNetworkPlayers[1].type = NPT_PEER;
                gNetworkPlayers[1].globalIndex = 1;
            }
            break;
        case PACKET_P2P_PUNCH:
            network_receive_punch(&p);
            break;
        case PACKET_P2P_PUNCH_ACK:
            network_receive_punch_ack(&p);
            break;
        case FAKE_PACKET_JOIN_DONE:
            /* как network_receive_join в игре: хост-игрок создан, save_id
             * вызван синхронно из обработки пакета (sRxAddr ещё валиден) */
            if (gNetworkType == NT_PEER && !sJoinSimDone) {
                gNetworkPlayers[1].connected = true;
                gNetworkPlayers[1].type = NPT_HOST;
                gNetworkPlayers[1].globalIndex = 0;
                gNetworkPlayers[1].localIndex = 1;
                gNetworkSystemP2p.save_id(1, 777);
                sJoinSimDone = 1;
            }
            break;
        case FAKE_PACKET_GAME:
            sGameRx++;
            if (localIndex == UNKNOWN_LOCAL_INDEX) { sUnknownGameRx++; }
            else if (!p2p_is_punched(localIndex)) { sEarlyGameRx++; }
            break;
        default:
            break;
    }
}

static void pump_until(bool (*cond)(void), int maxIters, int sleepUs) {
    for (int i = 0; i < maxIters && !cond(); i++) {
        gNetworkSystemP2p.update();
        usleep(sleepUs);
    }
}

static bool sChildPunched = false;
static bool cond_child_punched(void) { return p2p_is_punched(0); }
static bool cond_child_game(void) { return sGameRx > 0; }
static bool cond_host_bound(void) { return strcmp(gNetworkSystemP2p.get_id_str(1), "???") != 0; }
static bool cond_host_punched(void) { return p2p_is_punched(1); }
static bool cond_dummy(void) { return true; }

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    const unsigned int port = 17991;
    int pipeFds[2];
    if (pipe(pipeFds) != 0) { printf("FAIL: pipe\n"); return 1; }

    pid_t pid = fork();
    if (pid < 0) { printf("FAIL: fork\n"); return 1; }

    if (pid == 0) {
        /* ===================== пир (клиент) ===================== */
        close(pipeFds[0]);
        configP2pPort = 0;
        configJoinPort = port;
        snprintf(configJoinIp, sizeof(configJoinIp), "%s", "127.0.0.1");
        /* как в игре до JOIN: локальный игрок ещё не создан сетевым слоем,
         * слот 0 в таблице игроков — задел под self (type LOCAL);
         * хост-игрок появится только после JOIN (симулируем ниже) */
        gNetworkPlayers[0].type = NPT_LOCAL;
        gNetworkPlayers[0].globalIndex = 0;

        CHECK(gNetworkSystemP2p.initialize(NT_PEER, false), "child initialize");
        CHECK(p2p_session_token() == 0, "child token starts unknown");

        u8 joinPkt[1] = { FAKE_PACKET_JOIN };
        int rc = gNetworkSystemP2p.send(0, NULL, joinPkt, sizeof(joinPkt));
        CHECK(rc == 0, "child sends join to host slot 0 before punch");

        /* pump: update() шлёт PUNCH каждые 30 вызовов до ACK.
         * До JOIN-completion хост ещё не привязан к слоту: punched хранится
         * в отдельном host-состоянии транспорта, is_punched(0) его и читает. */
        pump_until(cond_child_punched, 600, 5000);
        sChildPunched = p2p_is_punched(0);
        CHECK(sChildPunched, "child punched to host (pre-bind host state)");
        CHECK(p2p_session_token() != 0, "child learned session token");

        /* привязка хоста к слоту произойдёт по FAKE_PACKET_JOIN_DONE от
         * родителя (внутри network_receive) — ждём и проверяем перенос */
        for (int i = 0; i < 600 && !sJoinSimDone; i++) {
            gNetworkSystemP2p.update();
            usleep(5000);
        }
        CHECK(sJoinSimDone, "child processed simulated JOIN (host slot bound)");
        CHECK(p2p_is_punched(1), "host punched state transferred to host slot on save_id");
        CHECK(p2p_is_punched(0), "host still punched via slot query");

        /* ждём игровой пакет от хоста (хост шлёт только после своего punch'а) */
        pump_until(cond_child_game, 600, 5000);
        CHECK(sGameRx >= 1, "child received game packet after punch");
        CHECK(sEarlyGameRx == 0, "no game packet arrived before punch (gate held)");

        u64 token = p2p_session_token();
        ssize_t written = write(pipeFds[1], &token, sizeof(token));
        CHECK(written == (ssize_t)sizeof(token), "child wrote token to pipe");
        close(pipeFds[1]);
        gNetworkSystemP2p.shutdown(false);
        printf("[p2p child] checks=%d failures=%d popups=%d unknownGameRx=%d\n", sChecks, sFailures, sPopupCount, sUnknownGameRx);
        fflush(stdout);
        _exit(sFailures == 0 ? 0 : 1);
    }

    /* ===================== хост (сервер) ===================== */
    close(pipeFds[1]);
    configP2pPort = port;
    gNetworkPlayers[0].type = NPT_LOCAL;
    gNetworkPlayers[0].globalIndex = 0;

    CHECK(gNetworkSystemP2p.initialize(NT_HOST, false), "host initialize");
    /* в игре это делает network_init; транспорт для NT_HOST сам не ставит */
    gNetworkType = NT_HOST;
    CHECK(p2p_session_token() != 0, "host generated session token");
    u64 hostToken = p2p_session_token();

    /* ждём, пока пир пришлёт JOIN и save_id привяжет его endpoint.
     * Детект быстрый (1 мс), пир punch'ит только на 30-м update (~150 мс) —
     * окно для проверки gate'а ниже детерминировано. */
    pump_until(cond_host_bound, 2000, 1000);
    CHECK(cond_host_bound(), "host bound peer endpoint via save_id");
    CHECK(gNetworkSystemP2p.get_id(1) == 4242, "host saved peer networkId");
    CHECK(sJoinRx >= 1, "host received join packet");
    CHECK(!p2p_is_punched(1), "peer not punched yet right after join");

    /* gate: игровой пакет неподбитому пиру обязан дропнуться транспортом */
    u8 gamePkt[1] = { FAKE_PACKET_GAME };
    int rc = gNetworkSystemP2p.send(1, NULL, gamePkt, sizeof(gamePkt));
    CHECK(rc == 0, "host send to unpunched peer returns ok (silent drop)");

    /* punch с обеих сторон: пир — PUNCH'ами, хост — своими (update) */
    pump_until(cond_host_punched, 600, 5000);
    CHECK(p2p_is_punched(1), "host punched after exchange");

    /* после punch'а: сначала JOIN-симуляция для ребёнка, затем игровой */
    u8 joinDonePkt[1] = { FAKE_PACKET_JOIN_DONE };
    rc = gNetworkSystemP2p.send(1, NULL, joinDonePkt, sizeof(joinDonePkt));
    CHECK(rc == 0, "host sends join-done to child");
    rc = gNetworkSystemP2p.send(1, NULL, gamePkt, sizeof(gamePkt));
    CHECK(rc == 0, "host sends game packet after punch");

    /* пир докладывает выученный токен — должен совпасть с нашим */
    u64 childToken = 0;
    ssize_t got = 0;
    char* dst = (char*)&childToken;
    while (got < (ssize_t)sizeof(childToken)) {
        ssize_t r = read(pipeFds[0], dst + got, sizeof(childToken) - (size_t)got);
        if (r <= 0) { break; }
        got += r;
    }
    close(pipeFds[0]);
    CHECK(got == (ssize_t)sizeof(childToken), "read child token from pipe");
    CHECK(childToken == hostToken, "child learned the host session token");

    int status = 0;
    waitpid(pid, &status, 0);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0, "child process checks passed");

    gNetworkSystemP2p.shutdown(false);
    (void)cond_dummy;
    printf("[p2p] %s: %d checks, %d failures\n", sFailures == 0 ? "PASS" : "FAIL", sChecks, sFailures);
    return sFailures == 0 ? 0 : 1;
}
