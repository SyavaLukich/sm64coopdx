/* harness_host_migration — интеграционный тест миграции хоста (фаза 8).
 *
 * Три процесса (fork) на loopback UDP, настоящие сетевые файлы:
 * network_player.c, network_utils.c, packet_read_write.c,
 * packet_reliable.c, packet_peer.c, packet_leaving.c,
 * packet_host_migration.c, packet_p2p.c, p2p.c, socket_linux.c.
 * Игра не линкуется: packet.c (диспетчер/рассылка) заменён минимальным
 * glue поверх транспорта (reliable-обёртка пропускается — надёжность
 * покрыта harness_reliable), JOIN/игровые стабы — как в harness_p2p,
 * но игроки создаются настоящим network_player_connected().
 *
 * Сценарий: хост (global 0) + пир A (global 1) + пир B (global 2).
 * Все пробиты и видят друг друга (endpoint'ы — через настоящий
 * PEER_ENDPOINTS signaling). Затем хост "умирает" (молчит), часы
 * пиров перематываются за NETWORK_PLAYER_TIMEOUT → настоящий
 * network_player_update дропает хоста → выборы: A (минимум) промоутится
 * в хоста и шлёт PACKET_HOST_MIGRATION; B принимает её.
 *
 * Проверяется: сессия НЕ завершается (network_shutdown не вызван),
 * A стал NT_HOST с новым токеном (epoch 1, save persisted), B принял
 * миграцию (хост=g1, тип NPT_HOST, тот же новый токен), детерминизм
 * выборов (B не промоутится сам и признаёт A).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include "pc/network/network.h"
#include "pc/network/network_player.h"
#include "pc/network/p2p/p2p.h"
static inline void force_peers_barely_alive(void);

/* --- глобалы игры (стабы; gNetworkPlayers определяет network_player.c) --- */
enum NetworkType gNetworkType = NT_NONE;
struct NetworkSystem* gNetworkSystem = NULL;
struct MarioState gMarioStates[MAX_PLAYERS];
struct Character gCharacters[1];
BehaviorScript* bhvMario = NULL;
#include "game/hardcoded.h" /* struct LevelValues (gLevelValues.entryLevel) */
struct LevelValues gLevelValues;
struct ServerSettings gServerSettings;
s16 gCurrSaveFileNum = 0;
s16 gCurrCourseNum = 0;
s16 gCurrActNum = 0;
s16 gCurrActStarNum = 0;
s16 gCurrLevelNum = 0;
s16 gCurrAreaIndex = 0;
char configPlayerName[MAX_CONFIG_STRING] = "Pipe";
unsigned int configPlayerModel = 0;
struct PlayerPalette configPlayerPalette = { 0 };
bool gCurrentlyJoining = false;
unsigned int configP2pPort = 0;
char configP2pPublicIp[MAX_CONFIG_STRING] = "";
char configP2pRelay[MAX_CONFIG_STRING] = "";
char configP2pRoom[MAX_CONFIG_STRING] = "";
unsigned int configP2pUpnp = 0;
char configLastInvite[MAX_CONFIG_STRING] = "";
unsigned int configJoinPort = 0;
char configJoinIp[MAX_CONFIG_STRING] = "";
s16 gMenuMode = -1;
s16 gCameraMovementFlags = 0;
bool gDjuiInPlayerMenu = false;

static int sChecks = 0;
static int sFailures = 0;
#define CHECK(cond, msg) do { \
    sChecks++; \
    if (!(cond)) { sFailures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg)); } \
} while (0)

/* --- фейковые часы (как в harness_common.c) --- */
static f32 sFakeClock = 0.0f;
void harness_set_clock(f32 t) { sFakeClock = t; }
f32 clock_elapsed(void) { return sFakeClock; }

/* --- счётчики побочных эффектов --- */
static int sShutdownCalls = 0;
static int sDoSaveCalls = 0;
static int sPopupCount = 0;

/* --- стабы внешних символов --- */
void lag_compensation_store(void) { }
void lag_compensation_clear(void) { }
void network_send_mod_list_request(void) { }
void network_send_level_area_inform(void) { }
bool smlua_call_event_hooks_HOOK_ON_PLAYER_CONNECTED(struct MarioState* m) { (void)m; return true; }
bool smlua_call_event_hooks_HOOK_ON_PLAYER_DISCONNECTED(struct MarioState* m) { (void)m; return true; }
void djui_popup_create(UNUSED const char* message, UNUSED int lines) { sPopupCount++; }
char* djui_language_get(UNUSED const char* section, UNUSED const char* key) { return ""; }
void djui_language_replace(UNUSED char* src, UNUSED char* dst, UNUSED int size, UNUSED char key, UNUSED char* value) { }
void djui_language_replace2(UNUSED char* src, UNUSED char* dst, UNUSED int size, UNUSED char k1, UNUSED char* v1, UNUSED char k2, UNUSED char* v2) { }
const char* get_level_name(UNUSED s16 courseNum, UNUSED s16 levelNum, UNUSED s16 areaIndex) { return ""; }
void obj_set_model(UNUSED struct Object* obj, UNUSED s32 modelID) { }
void init_mario_single_from_save_file(UNUSED struct MarioState* m, UNUSED u16 index) { }
struct SyncObject* sync_object_get_first(void) { return NULL; }
struct SyncObject* sync_object_get_next(void) { return NULL; }
void packet_ordered_clear(UNUSED u8 globalIndex) { }
void packet_process(UNUSED struct Packet* p) { }
void network_send_ping(UNUSED struct NetworkPlayer* toNp) { }
void network_send_keep_alive(UNUSED u8 localIndex) { }
void network_shutdown(UNUSED bool isError, UNUSED bool isSilent, UNUSED bool isDisconnect, UNUSED bool nextOpenLink) { sShutdownCalls++; }
void save_file_do_save(UNUSED s32 fileIndex, UNUSED s8 forceSave) { sDoSaveCalls++; }
bool djui_unicode_valid_char(const char* text) { (void)text; return true; }
char* djui_unicode_next_char(char* text) { return text + 1; }
bool mods_get_all_pausable(void) { return true; }
bool is_player_in_local_area(UNUSED struct MarioState* marioState) { return false; }
void network_on_init_area(void) { }
const struct PlayerPalette DEFAULT_MARIO_PALETTE = { 0 };

/* --- glue: отправка (min packet.c поверх транспорта) --- */
void network_send_to(u8 localIndex, struct Packet* p) {
    gNetworkSystemP2p.send(localIndex, NULL, p->buffer, p->cursor);
}

/* Broadcast как в packet.c (без reliable-обёртки и PLMT-фильтра). */
void network_send(struct Packet* p) {
    for (s32 i = 1; i < MAX_PLAYERS; i++) {
        if (gNetworkPlayers[i].connected) {
            network_send_to((u8)i, p);
        }
    }
}

/* Reliable-список packet_reliable.c дёргает этот хук на каждый ACK */
void* network_duplicate_address(u8 localIndex) {
    void* addr = gNetworkSystemP2p.dup_addr(localIndex);
    if (addr == NULL) { addr = calloc(1, 32); }
    return addr;
}

/* --- fake-пакеты поверх настоящих типов (как в harness_p2p) --- */
#define FAKE_PACKET_JOIN 42
#define FAKE_PACKET_JOIN_DONE 43 /* payload: u8 myGlobal */
#define FAKE_PACKET_JOINED_ACK 44 /* пир -> хост: JOIN_DONE обработан */

static int sJoined = 0;        /* пир: JOIN_DONE обработан */
static int sHostJoinsSeen = 0; /* хост: сколько пиров назначено */
static int sJoinAckCount = 0;  /* хост: JOINED_ACK получено */

static void host_on_fake_join(void* addr) {
    /* Зеркало packet_join.c (хост): слот по endpoint'у отправителя —
     * повторный JOIN_REQUEST уже подключённого не плодит дублей. */
    u8 localIndex = p2p_local_index_from_endpoint(addr);
    u8 globalIndex;
    if (localIndex != UNKNOWN_LOCAL_INDEX && localIndex != 0) {
        globalIndex = localIndex; /* identity mapping у хоста */
    } else {
        globalIndex = UNKNOWN_LOCAL_INDEX;
        for (u32 i = 1; i < MAX_PLAYERS; i++) {
            if (!gNetworkPlayers[i].connected) { globalIndex = (u8)i; break; }
        }
        if (globalIndex == UNKNOWN_LOCAL_INDEX) { return; }
        /* save_id синхронно в обработке пакета: привязка по sRxAddr */
        gNetworkSystemP2p.save_id(globalIndex, 1000 + globalIndex);
        static const struct PlayerPalette palette = { 0 };
        network_player_connected(NPT_PEER, globalIndex, 0, &palette, "Peer", "0");
        sHostJoinsSeen++;
    }

    /* как в packet_join: сначала JOIN_DONE джойнеру, затем signaling */
    struct Packet done = { 0 };
    packet_init(&done, (enum PacketType)FAKE_PACKET_JOIN_DONE, true, PLMT_NONE);
    packet_write(&done, &globalIndex, sizeof(u8));
    network_send_to(globalIndex, &done);

    network_send_peer_joined(&gNetworkPlayers[globalIndex]);
    network_send_peer_endpoints(globalIndex);
    for (u32 i = 1; i < MAX_PLAYERS; i++) {
        if (gNetworkPlayers[i].connected && i != globalIndex) {
            network_send_peer_joined(&gNetworkPlayers[i]);
        }
    }
}

static void peer_on_fake_join_done(struct Packet* p) {
    if (gNetworkPlayerLocal != NULL) { return; }
    u8 myGlobal = 0;
    packet_read(p, &myGlobal, sizeof(u8));

    /* как network_receive_join: хост-игрок, save_id хост-слота, локальный */
    network_player_connected(NPT_HOST, 0, 0, &DEFAULT_MARIO_PALETTE, "Player", "0");
    gNetworkSystemP2p.save_id(1, 777);
    network_player_connected(NPT_LOCAL, myGlobal, 0, &DEFAULT_MARIO_PALETTE, "Me", "0");
    sJoined = 1;
    u8 ackPkt[1] = { FAKE_PACKET_JOINED_ACK };
    gNetworkSystemP2p.send(network_host_local_index(), NULL, ackPkt, sizeof(ackPkt));
}

void network_receive(u8 localIndex, void* addr, u8* data, u16 dataLength) {
    if (dataLength == 0) { return; }

    struct Packet p;
    memset(&p, 0, sizeof(p));
    p.localIndex = localIndex;
    p.dataLength = dataLength;
    p.cursor = 3; /* как network_receive в network.c: header type+seqId пропущен */
    memcpy(p.buffer, data, dataLength);
    if (!packet_initial_read(&p)) { return; } /* flags/dest (+ordered, если бит) — как в packet.c */

    switch (data[0]) {
        case FAKE_PACKET_JOIN:
            if (gNetworkType == NT_HOST) { host_on_fake_join(addr); }
            break;
        case FAKE_PACKET_JOINED_ACK:
            if (gNetworkType == NT_HOST) { sJoinAckCount++; }
            break;
        case FAKE_PACKET_JOIN_DONE:
            if (gNetworkType == NT_PEER) { peer_on_fake_join_done(&p); }
            break;
        case PACKET_P2P_PUNCH:        network_receive_punch(&p);             break;
        case PACKET_P2P_PUNCH_ACK:    network_receive_punch_ack(&p);         break;
        case PACKET_PEER_ENDPOINTS:   network_receive_peer_endpoints(&p);    break;
        case PACKET_PEER_JOINED:      network_receive_peer_joined(&p);       break;
        case PACKET_PEER_LEFT:        network_receive_peer_left(&p);         break;
        case PACKET_LEAVING:          network_receive_leaving(&p);           break;
        case PACKET_HOST_MIGRATION:   network_receive_host_migration(&p);    break;
        default: break;
    }
}

/* Хост в тесте «жив», но настоящий network_player_update не крутится;
 * освежаем lastReceived пиров давлением, иначе они «умирают» в тесте
 * раньше времени (часы у них заморожены на 0, а lastReceived ставился
 * fake-часами при создании — реальный elapsed). */
static void force_peers_barely_alive(void) {
    float now = clock_elapsed();
    for (s32 i = 1; i < MAX_PLAYERS; i++) {
        if (gNetworkPlayers[i].connected) {
            gNetworkPlayers[i].lastReceived = now;
        }
    }
}

static void pump(int iters, int sleepUs) {
    for (int i = 0; i < iters; i++) {
        gNetworkSystemP2p.update();
        usleep(sleepUs);
    }
}

struct MigResult {
    int checks;
    int failures;
    int networkType;
    int hostGlobal;
    u32 epoch;
    u64 token;
    int shutdownCalls;
    int doSaveCalls;
};

static const unsigned int kPort = 17992;

/* ===================== пир ===================== */

static void peer_main(int deathReadFd, int resultWriteFd, const char* tag) {
    configP2pPort = 0;
    configJoinPort = kPort;
    snprintf(configJoinIp, sizeof(configJoinIp), "%s", "127.0.0.1");
    gNetworkSystem = &gNetworkSystemP2p;

    CHECK(gNetworkSystemP2p.initialize(NT_PEER, false), "peer initialize");

    /* join: ретрансмит FAKE_JOIN до JOIN_DONE (как JOIN_REQUEST-цикл игры) */
    u8 joinPkt[1] = { FAKE_PACKET_JOIN };
    for (int i = 0; i < 8000 && !sJoined; i++) {
        if (i % 100 == 0) { gNetworkSystemP2p.send(0, NULL, joinPkt, sizeof(joinPkt)); }
        gNetworkSystemP2p.update();
        usleep(1000);
    }
    CHECK(sJoined, "peer joined (simulated JOIN via real network_player_connected)");
    CHECK(gNetworkPlayerLocal != NULL, "local player created");
    if (gNetworkPlayerLocal == NULL) { _exit(1); }
    u8 myGlobal = gNetworkPlayerLocal->globalIndex;
    printf("[mig %s] joined as global %d\n", tag, myGlobal);

    /* punch с хостом и с другим пиром (endpoint'ы — signaling фазы 4) */
    u8 otherGlobal = (myGlobal == 1) ? 2 : 1;
    bool ready = false;
    for (int i = 0; i < 8000 && !ready; i++) {
        gNetworkSystemP2p.update();
        usleep(1000);
        u8 otherLocal = network_local_index_from_global(otherGlobal);
        ready = p2p_is_punched(network_host_local_index())
             && otherLocal != UNKNOWN_LOCAL_INDEX
             && p2p_is_punched(otherLocal);
    }
    CHECK(ready, "peer punched to host and the other peer");

    /* ждём смерти хоста: EOF на death-pipe, когда родитель закроет конец */
    char sink;
    ssize_t r;
    do { r = read(deathReadFd, &sink, 1); } while (r > 0);
    printf("[mig %s] host silent, running detection\n", tag);

    u64 preToken = p2p_session_token();
    CHECK(preToken != 0, "peer learned the old host session token");

    /* перемотка часов за NETWORK_PLAYER_TIMEOUT; живой пир освежаем
     * вручную (его трафик в тесте стабнут), хост остаётся молчуном */
    harness_set_clock(100.0f);
    for (s32 i = 1; i < MAX_PLAYERS; i++) {
        struct NetworkPlayer* np = &gNetworkPlayers[i];
        if (np->connected && np->globalIndex != 0 && np->globalIndex != myGlobal) {
            np->lastReceived = 100.0f;
            np->lastSent = 100.0f;
        }
    }

    network_player_update(); /* настоящий детект: дроп хоста + выборы */
    pump(2000, 1000);        /* доставка PACKET_HOST_MIGRATION по UDP */
    network_player_update(); /* settle: повторный update идемпотентен */
    pump(500, 1000);

    if (myGlobal == 1) {
        CHECK(gNetworkType == NT_HOST, "A (smallest global) promoted to host");
        CHECK(network_host_epoch() == 1, "A epoch is 1");
        CHECK(sDoSaveCalls >= 1, "A persisted its save buffer on promotion");
    } else {
        CHECK(gNetworkType == NT_PEER, "B stayed peer (deterministic election, no self-promote)");
        CHECK(network_host_epoch() == 1, "B accepted epoch 1");
        u8 l1 = network_local_index_from_global(1);
        CHECK(l1 != UNKNOWN_LOCAL_INDEX && gNetworkPlayers[l1].type == NPT_HOST,
              "B marked A's player entry NPT_HOST");
    }
    CHECK(gNetworkPlayerHost != NULL && gNetworkPlayerHost->globalIndex == 1,
          "host pointer is global 1");
    CHECK(p2p_session_token() != 0 && p2p_session_token() != preToken, "session token rotated");
    CHECK(sShutdownCalls == 0, "session NOT shut down on host loss");

    struct MigResult res = { 0 };
    res.checks = sChecks;
    res.failures = sFailures;
    res.networkType = gNetworkType;
    res.hostGlobal = (gNetworkPlayerHost != NULL) ? (int)gNetworkPlayerHost->globalIndex : -1;
    res.epoch = network_host_epoch();
    res.token = p2p_session_token();
    res.shutdownCalls = sShutdownCalls;
    res.doSaveCalls = sDoSaveCalls;

    printf("[mig child %s] checks=%d failures=%d\n", tag, sChecks, sFailures);
    fflush(stdout);
    ssize_t w = write(resultWriteFd, &res, sizeof(res));
    (void)w;
    _exit(sFailures == 0 ? 0 : 1);
}

/* ===================== хост (родитель) ===================== */

static int read_full(int fd, void* buf, size_t len) {
    size_t got = 0;
    char* dst = (char*)buf;
    while (got < len) {
        ssize_t r = read(fd, dst + got, len - got);
        if (r <= 0) { break; }
        got += (size_t)r;
    }
    return got == len;
}

int main(int argc, char** argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc >= 4) {
        /* переexec'нутый пир: argv = роль, deathReadFd, resultWriteFd */
        peer_main(atoi(argv[2]), atoi(argv[3]), argv[1]);
        _exit(9);
    }

    int deathPipe[2], resPipeA[2], resPipeB[2];
    if (pipe(deathPipe) != 0 || pipe(resPipeA) != 0 || pipe(resPipeB) != 0) {
        printf("FAIL: pipe\n");
        return 1;
    }

    pid_t childA = fork();
    if (childA == 0) {
        close(deathPipe[1]); close(resPipeA[0]); close(resPipeB[0]); close(resPipeB[1]);
        char fd1[16], fd2[16];
        snprintf(fd1, sizeof(fd1), "%d", deathPipe[0]);
        snprintf(fd2, sizeof(fd2), "%d", resPipeA[1]);
        execl("/proc/self/exe", "harness_host_migration", "A", fd1, fd2, (char*)NULL);
        _exit(9);
    }
    pid_t childB = fork();
    if (childB == 0) {
        close(deathPipe[1]); close(resPipeB[0]); close(resPipeA[0]); close(resPipeA[1]);
        char fd1[16], fd2[16];
        snprintf(fd1, sizeof(fd1), "%d", deathPipe[0]);
        snprintf(fd2, sizeof(fd2), "%d", resPipeB[1]);
        execl("/proc/self/exe", "harness_host_migration", "B", fd1, fd2, (char*)NULL);
        _exit(9);
    }
    if (childA < 0 || childB < 0) { printf("FAIL: fork\n"); return 1; }

    close(deathPipe[0]); close(resPipeA[1]); close(resPipeB[1]);

    configP2pPort = kPort;
    gNetworkSystem = &gNetworkSystemP2p;
    CHECK(gNetworkSystemP2p.initialize(NT_HOST, false), "host initialize");
    gNetworkType = NT_HOST; /* в игре это делает network_init */
    u64 hostToken = p2p_session_token();
    CHECK(hostToken != 0, "host generated session token");

    bool setup = false;
    for (int i = 0; i < 15000 && !setup; i++) {
        gNetworkSystemP2p.update();
        usleep(1000);
        force_peers_barely_alive();
        setup = gNetworkPlayers[1].connected && gNetworkPlayers[2].connected
             && p2p_is_punched(1) && p2p_is_punched(2) && sJoinAckCount >= 2;
    }
    CHECK(gNetworkPlayers[1].connected && gNetworkPlayers[2].connected, "host sees both peers connected");
    CHECK(sHostJoinsSeen == 2, "host assigned globals 1 and 2 exactly once");
    CHECK(p2p_is_punched(1) && p2p_is_punched(2), "host punched both peers");

    /* хост "умирает": молчание + EOF детям (процесс жив, но не шлёт) */
    close(deathPipe[1]);
    printf("[mig host] silent now (simulated crash)\n");

    struct MigResult resA = { 0 }, resB = { 0 };
    int okA = read_full(resPipeA[0], &resA, sizeof(resA));
    int okB = read_full(resPipeB[0], &resB, sizeof(resB));
    close(resPipeA[0]); close(resPipeB[0]);

    int statusA = 0, statusB = 0;
    waitpid(childA, &statusA, 0);
    waitpid(childB, &statusB, 0);

    CHECK(okA && okB, "both peers reported results");
    CHECK(WIFEXITED(statusA) && WEXITSTATUS(statusA) == 0, "peer A checks passed");
    CHECK(WIFEXITED(statusB) && WEXITSTATUS(statusB) == 0, "peer B checks passed");
    const struct MigResult* hostRes = (resA.networkType == NT_HOST) ? &resA : &resB;
    const struct MigResult* peerRes = (resA.networkType == NT_HOST) ? &resB : &resA;
    CHECK(resA.token == resB.token && resA.token != 0, "both peers share the new session token");
    CHECK(resA.token != hostToken, "new token differs from the dead host's");
    CHECK(hostRes->networkType == NT_HOST && peerRes->networkType == NT_PEER, "exactly one peer is host (deterministic election)");
    CHECK(hostRes->hostGlobal == 1 && peerRes->hostGlobal == 1, "both peers agree the host is global 1 (smallest survivor)");
    CHECK(resA.epoch == 1 && resB.epoch == 1, "both peers at epoch 1");
    CHECK(resA.shutdownCalls == 0 && resB.shutdownCalls == 0, "no network_shutdown on host loss");
    CHECK(hostRes->doSaveCalls >= 1, "new host persisted the save");

    sChecks += resA.checks + resB.checks;
    sFailures += resA.failures + resB.failures;

    gNetworkSystemP2p.shutdown(false);
    printf("[host_migration] %s: %d checks, %d failures\n",
           sFailures == 0 ? "PASS" : "FAIL", sChecks, sFailures);
    return sFailures == 0 ? 0 : 1;
}
