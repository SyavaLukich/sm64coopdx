/* Harness фазы 0: блоки syncId ((globalIndex+1)*4096 .. +4096).
 * Линкует настоящий src/pc/network/sync_object.c (стабная hmap
 * и минимальный struct Object — см. tests/p2p/stubs/types.h).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "harness_common.h"
#include "pc/network/network.h"
#include "pc/network/sync_object.h"

/* Не объявлена в sync_object.h, но это экспортируемая функция sync_object.c */
u32 sync_object_get_available_local_id(void);

#define MAX_TRACKED_OBJECTS 40
static struct Object* sTracked[MAX_TRACKED_OBJECTS];
static int sTrackedCount = 0;

static struct Object* make_object(u8 ctx) {
    struct Object* o = calloc(1, sizeof(struct Object));
    o->ctx = ctx;
    o->behavior = (BehaviorScript*)0x1;
    if (sTrackedCount < MAX_TRACKED_OBJECTS) {
        sTracked[sTrackedCount++] = o;
    }
    return o;
}

static void cleanup_objects(void) {
    /* Отложенное освобождение в sync_object: forget + прокачка update.
     * После этого SyncObject'ы свободны, Object'ы можно free'ить. */
    for (int i = 0; i < sTrackedCount; i++) {
        if (sTracked[i]->oSyncID != 0) {
            sync_object_forget(sTracked[i]->oSyncID);
        }
    }
    for (int i = 0; i < 15; i++) {
        sync_objects_update();
    }
    for (int i = 0; i < sTrackedCount; i++) {
        free(sTracked[i]);
    }
    sTrackedCount = 0;
}

static void set_self_global(u8 globalIndex) {
    memset(gNetworkPlayers, 0, sizeof(gNetworkPlayers));
    gNetworkPlayers[0].globalIndex = globalIndex;
    gNetworkPlayerLocal = &gNetworkPlayers[0];
}

static void test_available_id_blocks(void) {
    gNetworkAreaLoaded = true;
    /* Для каждого globalIndex: get_available_local_id попадает в свой блок,
     * блоки разных игроков не пересекаются, занятые id пропускаются. */
    for (u32 g = 0; g < MAX_PLAYERS; g++) {
        set_self_global((u8)g);
        u32 start = (g + 1) * SYNC_ID_BLOCK_SIZE;
        u32 end = start + SYNC_ID_BLOCK_SIZE;

        u32 id1 = sync_object_get_available_local_id();
        CHECK(id1 >= start && id1 < end, "available id inside own block");

        struct Object* o1 = make_object(1);
        CHECK(sync_object_set_id(o1), "set_id succeeds for first object");
        CHECK_EQ_U32(o1->oSyncID, id1, "set_id assigns the available id");

        u32 id2 = sync_object_get_available_local_id();
        CHECK(id2 != id1 && id2 >= start && id2 < end, "next available id is free and in block");

        struct Object* o2 = make_object(1);
        CHECK(sync_object_set_id(o2), "set_id succeeds for second object");
        CHECK_EQ_U32(o2->oSyncID, id2, "second object gets the next free id");
        /* sync_object_set_id регистрирует объект в мапе, но флаг
         * COOP_OBJ_FLAG_INITIALIZED ставит только sync_object_init,
         * поэтому проверяем именно регистрацию в мапе. */
        CHECK(sync_object_get(o2->oSyncID) != NULL, "second object registered in map");
        CHECK(sync_object_get_object(o2->oSyncID) == o2, "map returns the same object");

        /* get_available не возвращает занятые id */
        u32 id3 = sync_object_get_available_local_id();
        CHECK(id3 != id1 && id3 != id2, "available id skips occupied ids");
    }
}

static void test_loading_ids_below_block(void) {
    /* Пока область не загружена, id выдаются из [1, SYNC_ID_BLOCK_SIZE). */
    gNetworkAreaLoaded = false;
    set_self_global(3);
    struct Object* o = make_object(1);
    CHECK(sync_object_set_id(o), "loading set_id succeeds");
    CHECK(o->oSyncID >= 1 && o->oSyncID < SYNC_ID_BLOCK_SIZE, "loading id below first block");
    gNetworkAreaLoaded = true;
}

static void test_zero_ctx_quirk(void) {
    /* Baseline-к quirк: объект без ctx получает set_id()==true,
     * но oSyncID остаётся 0 (id не регистрируется). Зафиксировано,
     * чтобы изменение стало осознанным решением, а не сюрпризом. */
    gNetworkAreaLoaded = true;
    set_self_global(5);
    struct Object* o = make_object(0);
    CHECK(sync_object_set_id(o), "ctx==0: set_id returns true (baseline quirk)");
    CHECK_EQ_U32(o->oSyncID, 0, "ctx==0: oSyncID stays 0 (baseline quirk)");
}

int main(void) {
    sync_objects_init_system();
    test_available_id_blocks();
    test_loading_ids_below_block();
    test_zero_ctx_quirk();
    cleanup_objects();
    return harness_finish("sync_id");
}
