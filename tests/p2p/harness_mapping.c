/* Harness фазы 0: local<->global маппинг индексов.
 * Линкует настоящий src/pc/network/network_utils.c.
 * Инвариант: для валидных конфигураций обе функции взаимно обратны,
 * local 0 = self, local 1 = host (global 0), кроме self == 0 (хост),
 * где маппинг — тождественный. С фазы 3 биекция держится для всех
 * self = 0..15 (раньше self=0 был вырожденным: коллизия local 0/1 -> 0).
 */
#include <stdio.h>
#include <string.h>
#include "harness_common.h"
#include "pc/network/network.h"
#include "pc/network/network_utils.h"

static void set_self(u8 globalIndex) {
    memset(gNetworkPlayers, 0, sizeof(gNetworkPlayers));
    gNetworkPlayers[0].globalIndex = globalIndex;
    gNetworkPlayers[0].localIndex = 0;
    gNetworkPlayerLocal = &gNetworkPlayers[0];
}

static void test_server_identity(void) {
    gNetworkType = NT_SERVER;
    set_self(0);
    CHECK(network_is_server(), "NT_SERVER: network_is_server()==true");
    for (u32 i = 0; i < MAX_PLAYERS; i++) {
        CHECK_EQ_U32(network_global_index_from_local((u8)i), i, "server: global_from_local identity");
        CHECK_EQ_U32(network_local_index_from_global((u8)i), i, "server: local_from_global identity");
    }
}

static void test_client_bijection(void) {
    gNetworkType = NT_CLIENT;
    /* Полный перебор self = 0..15 (0 — хост как обычный пир, фаза 3). */
    for (u32 self = 0; self < MAX_PLAYERS; self++) {
        set_self((u8)self);
        CHECK(!network_is_server(), "NT_CLIENT: network_is_server()==false");
        CHECK_EQ_U32(network_global_index_from_local(0), self, "client: local 0 -> self global");
        if (self != 0) {
            CHECK_EQ_U32(network_global_index_from_local(1), 0, "client: local 1 -> host global 0");
        }
        CHECK_EQ_U32(network_local_index_from_global((u8)self), 0, "client: self global -> local 0");
        if (self != 0) {
            CHECK_EQ_U32(network_local_index_from_global(0), 1, "client: host global 0 -> local 1");
        }
        for (u32 local = 0; local < MAX_PLAYERS; local++) {
            u8 g = network_global_index_from_local((u8)local);
            CHECK_EQ_U32(network_local_index_from_global(g), local, "client: local->global->local == identity");
        }
        for (u32 global = 0; global < MAX_PLAYERS; global++) {
            u8 l = network_local_index_from_global((u8)global);
            CHECK_EQ_U32(network_global_index_from_local(l), global, "client: global->local->global == identity");
        }
    }
}

static void test_self_zero_mesh(void) {
    /* Регрессия фазы 3: self-global == 0 (хост) раньше давал коллизию
     * local 0 и local 1 -> global 0 (явная ветка "local 1 = сервер").
     * В mesh-формуле host identity выводится из selfGlobal == 0 без
     * спецкейса типа сети: маппинг тождественный и биективный. */
    gNetworkType = NT_CLIENT;
    set_self(0);
    CHECK_EQ_U32(network_global_index_from_local(0), 0, "self=0: local 0 -> 0");
    CHECK_EQ_U32(network_global_index_from_local(1), 1, "self=0: local 1 -> 1 (no collision)");
    CHECK_EQ_U32(network_local_index_from_global(0), 0, "self=0: global 0 -> local 0");
    CHECK_EQ_U32(network_local_index_from_global(1), 1, "self=0: global 1 -> local 1");
}

static void test_null_local(void) {
    gNetworkType = NT_CLIENT;
    gNetworkPlayerLocal = NULL;
    CHECK_EQ_U32(network_global_index_from_local(2), UNKNOWN_GLOBAL_INDEX, "NULL local: global unknown");
    CHECK_EQ_U32(network_local_index_from_global(2), UNKNOWN_LOCAL_INDEX, "NULL local: local unknown");
}

int main(void) {
    test_server_identity();
    test_client_bijection();
    test_self_zero_mesh();
    test_null_local();
    return harness_finish("mapping");
}
