#ifndef P2P_TEST_TYPES_H
#define P2P_TEST_TYPES_H

/* Минимальная замена include/types.h для автономных harness'ов.
 * Даёт только те типы/константы, которые нужны сетевым файлам
 * (packet_read_write.c, packet_reliable.c, packet_ordered.c,
 * network_utils.c, sync_object.c). Остальной игровой types.h
 * (SDL, dynos и т.д.) в harness не тянется.
 */
#include <PR/ultratypes.h>
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>

#ifndef UNUSED
#define UNUSED __attribute__((__unused__))
#endif

typedef u8 Color[3];
typedef uintptr_t BehaviorScript;
typedef u8 Texture;

#ifndef MAX_PLAYERS
#define MAX_PLAYERS 16
#endif

/* как в настоящем include/types.h:602-607 */
#define COOP_OBJ_FLAG_NON_SYNC    (1 << 2)
#define COOP_OBJ_FLAG_INITIALIZED (1 << 3)

/* Минимальные facsimile структур, нужные sync_object.c.
 * Поля/типы соответствуют реальным (object_fields.h / types.h). */
struct Object {
    struct {
        struct {
            f32 pos[3];
        } gfx;
    } header;
    u32 oSyncID;
    u8 ctx;
    struct Object* parentObj;
    BehaviorScript* behavior;
    u32 coopFlags;
    u16 activeFlags;
    s32 oHeldState;
    s32 heldByPlayerIndex;
    f32 oPosX;
    f32 oPosY;
    f32 oPosZ;
};

/* network_player.c (harness_host_migration): update_model пишет
 * m->character и читает character->modelId. */
struct Character {
    s32 modelId;
};

struct MarioState {
    struct Object* marioObj;
    struct Object* heldByObj;
    struct Character* character;
    f32 pos[3];
};

extern struct MarioState gMarioStates[];

#endif
