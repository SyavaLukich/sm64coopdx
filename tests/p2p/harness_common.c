/* Стаб-рантайм для harness'ов tests/p2p (фаза 0 плана P2P).
 * Даёт определения глобалов и внешних символов, которые ожидают
 * настоящие сетевые .c файлы, но не тянет всю игру.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "harness_common.h"
#include "pc/utils/misc.h"
#include "data/dynos_cmap.cpp.h"

/* ------------------------------------------------------------------ */
/* Глобалы игры (определения как в настоящих .c файлах)                */
/* ------------------------------------------------------------------ */
struct NetworkPlayer gNetworkPlayers[MAX_PLAYERS];
struct NetworkPlayer* gNetworkPlayerLocal = NULL;
struct NetworkPlayer* gNetworkPlayerServer = NULL;
enum NetworkType gNetworkType = NT_NONE;
struct NetworkSystem* gNetworkSystem = NULL;
bool gNetworkAreaLoaded = false;
bool gNetworkAreaSyncing = false;
u32 gNetworkAreaTimer = 0;
u32 gNetworkAreaTimerClock = 0;
void* gNetworkServerAddr = NULL;
struct ServerSettings gServerSettings = { 0 };
struct NametagsSettings gNametagsSettings = { 0 };
bool gNetworkSentJoin = false;
u16 gNetworkRequestLocationTimer = 0;
u8 gDebugPacketIdBuffer[256];
u8 gDebugPacketSentBuffer[256];
u8 gDebugPacketOnBuffer = 0;
u32 gNetworkStartupTimer = 0;

s16 gCurrCourseNum = 0;
s16 gCurrActStarNum = 0;
s16 gCurrLevelNum = 0;
s16 gCurrAreaIndex = 0;

struct MarioState gMarioStates[MAX_PLAYERS];
struct Object* gCurrentObject = NULL;
s16 gCameraMovementFlags = 0;
s16 gMenuMode = -1;
bool gDjuiInPlayerMenu = false;

/* ------------------------------------------------------------------ */
/* Фейковые часы                                                       */
/* ------------------------------------------------------------------ */
static f32 sFakeClock = 0.0f;

void harness_set_clock(f32 t) { sFakeClock = t; }
f32 harness_get_clock(void) { return sFakeClock; }

f32 clock_elapsed(void) { return sFakeClock; }

/* ------------------------------------------------------------------ */
/* Перехват отправки и обработки пакетов                               */
/* ------------------------------------------------------------------ */
int harness_send_to_count = 0;
u8 harness_last_send_local_index = 0;
int harness_last_send_packet_type = -1;
u16 harness_last_send_seq_id = 0;
int harness_ack_count = 0;
u16 harness_last_ack_seq_id = 0;

int harness_processed_count = 0;
u8 harness_processed_from[HARNESS_MAX_PROCESSED];
u16 harness_processed_group[HARNESS_MAX_PROCESSED];
u16 harness_processed_seq[HARNESS_MAX_PROCESSED];
int harness_processed_type[HARNESS_MAX_PROCESSED];
u8 harness_processed_marker[HARNESS_MAX_PROCESSED];

void harness_reset_captures(void) {
    harness_send_to_count = 0;
    harness_last_send_local_index = 0;
    harness_last_send_packet_type = -1;
    harness_last_send_seq_id = 0;
    harness_ack_count = 0;
    harness_last_ack_seq_id = 0;
    harness_processed_count = 0;
    memset(harness_processed_from, 0, sizeof(harness_processed_from));
    memset(harness_processed_group, 0, sizeof(harness_processed_group));
    memset(harness_processed_seq, 0, sizeof(harness_processed_seq));
    memset(harness_processed_type, 0, sizeof(harness_processed_type));
    memset(harness_processed_marker, 0, sizeof(harness_processed_marker));
}

/* Стаб network_send_to (настоящий — в network.c, в harness не линкуется). */
void network_send_to(u8 localIndex, struct Packet* p) {
    harness_send_to_count++;
    harness_last_send_local_index = localIndex;
    harness_last_send_packet_type = (int)p->packetType;
    harness_last_send_seq_id = p->seqId;
    if (p->packetType == PACKET_ACK) {
        harness_ack_count++;
        /* ACK создаётся с PLMT_NONE: заголовок 5 байт, seqId — payload с offset 5 */
        memcpy(&harness_last_ack_seq_id, &p->buffer[5], sizeof(u16));
    }
}

/* Стаб packet_process (настоящий — в packet.c). */
void packet_process(struct Packet* p) {
    if (harness_processed_count < HARNESS_MAX_PROCESSED) {
        int i = harness_processed_count;
        harness_processed_from[i] = p->orderedFromGlobalId;
        harness_processed_group[i] = p->orderedGroupId;
        harness_processed_seq[i] = p->orderedSeqId;
        harness_processed_type[i] = (int)p->packetType;
        harness_processed_marker[i] = p->buffer[1];
    }
    harness_processed_count++;
}

/* Стаб network_duplicate_address: просто токен кучи (reliable его free'ит). */
void* network_duplicate_address(u8 localIndex) {
    (void)localIndex;
    return calloc(1, 16);
}

/* ------------------------------------------------------------------ */
/* Прочие стабы внешних символов                                       */
/* ------------------------------------------------------------------ */
u8 network_player_connected_count(void) { return 1; }
bool mods_get_all_pausable(void) { return true; }
s32 get_id_from_behavior(void* behavior) { (void)behavior; return 0; }
bool is_player_in_local_area(struct MarioState* marioState) { (void)marioState; return false; }
void network_on_init_area(void) { }
/* Нужно sync_object_forget для id < SYNC_ID_BLOCK_SIZE (packet_area.c). */
void area_remove_sync_ids_add(u32 syncId) { (void)syncId; }
void area_remove_sync_ids_clear(void) { }

/* ------------------------------------------------------------------ */
/* Мини-hmap (массив пар ключ/значение) для sync_object.c              */
/* ------------------------------------------------------------------ */
struct HarnessMap {
    int64_t* keys;
    void** vals;
    size_t len;
    size_t cap;
    size_t iter;
};

void* hmap_create(bool useUnordered) {
    (void)useUnordered;
    struct HarnessMap* m = calloc(1, sizeof(struct HarnessMap));
    m->cap = 64;
    m->keys = calloc(m->cap, sizeof(int64_t));
    m->vals = calloc(m->cap, sizeof(void*));
    return m;
}

static struct HarnessMap* as_map(void* map) { return (struct HarnessMap*)map; }

void* hmap_get(void* map, int64_t k) {
    struct HarnessMap* m = as_map(map);
    if (m == NULL) { return NULL; }
    for (size_t i = 0; i < m->len; i++) {
        if (m->keys[i] == k) { return m->vals[i]; }
    }
    return NULL;
}

void hmap_put(void* map, int64_t k, void* v) {
    struct HarnessMap* m = as_map(map);
    if (m == NULL) { return; }
    for (size_t i = 0; i < m->len; i++) {
        if (m->keys[i] == k) { m->vals[i] = v; return; }
    }
    if (m->len == m->cap) {
        m->cap *= 2;
        m->keys = realloc(m->keys, m->cap * sizeof(int64_t));
        m->vals = realloc(m->vals, m->cap * sizeof(void*));
    }
    m->keys[m->len] = k;
    m->vals[m->len] = v;
    m->len++;
}

void hmap_del(void* map, int64_t k) {
    struct HarnessMap* m = as_map(map);
    if (m == NULL) { return; }
    for (size_t i = 0; i < m->len; i++) {
        if (m->keys[i] == k) {
            m->len--;
            m->keys[i] = m->keys[m->len];
            m->vals[i] = m->vals[m->len];
            return;
        }
    }
}

void hmap_clear(void* map) {
    struct HarnessMap* m = as_map(map);
    if (m == NULL) { return; }
    m->len = 0;
    m->iter = 0;
}

void hmap_destroy(void* map) {
    struct HarnessMap* m = as_map(map);
    if (m == NULL) { return; }
    free(m->keys); free(m->vals); free(m);
}

size_t hmap_len(void* map) {
    struct HarnessMap* m = as_map(map);
    return (m == NULL) ? 0 : m->len;
}

void* hmap_begin(void* map) {
    struct HarnessMap* m = as_map(map);
    if (m == NULL) { return NULL; }
    m->iter = 0;
    return (m->len > 0) ? m->vals[0] : NULL;
}

void* hmap_next(void* map) {
    struct HarnessMap* m = as_map(map);
    if (m == NULL) { return NULL; }
    m->iter++;
    return (m->iter < m->len) ? m->vals[m->iter] : NULL;
}

/* ------------------------------------------------------------------ */
/* Фреймворк                                                           */
/* ------------------------------------------------------------------ */
int harness_checks = 0;
int harness_failures = 0;

void harness_wire_to_rx(struct Packet* rx, struct Packet* tx) {
    memset(rx, 0, sizeof(*rx));
    memcpy(rx->buffer, tx->buffer, tx->dataLength);
    rx->dataLength = tx->dataLength;
    rx->cursor = 3; /* как в network_receive: network.c (.cursor = 3) */
    rx->packetType = tx->packetType;
}

int harness_finish(const char* name) {
    printf("[%s] %s: %d checks, %d failures\n", name,
           (harness_failures == 0) ? "PASS" : "FAIL", harness_checks, harness_failures);
    return (harness_failures == 0) ? 0 : 1;
}
