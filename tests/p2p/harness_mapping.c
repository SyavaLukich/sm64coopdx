/* Harness фазы 0: local<->global маппинг индексов.
 * Линкует настоящий src/pc/network/network_utils.c.
 * Инвариант: для валидных конфигураций обе функции взаимно обратны,
 * local 0 = self, local 1 = server/host (global 0).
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
    /* Клиентский self-global никогда не бывает 0 (0 — хост),
     * поэтому проверяем self = 1..15: полный перебор. */
    for (u32 self = 1; self < MAX_PLAYERS; self++) {
        set_self((u8)self);
        CHECK(!network_is_server(), "NT_CLIENT: network_is_server()==false");
        CHECK_EQ_U32(network_global_index_from_local(0), self, "client: local 0 -> self global");
        CHECK_EQ_U32(network_global_index_from_local(1), 0, "client: local 1 -> server global 0");
        CHECK_EQ_U32(network_local_index_from_global((u8)self), 0, "client: self global -> local 0");
        CHECK_EQ_U32(network_local_index_from_global(0), 1, "client: server global 0 -> local 1");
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

static void test_client_self_zero_degenerate(void) {
    /* Известный вырожденный случай (зафиксирован как baseline):
     * клиент с self-global == 0 даёт коллизию local 0 и local 1 -> global 0.
     * В реальной сессии self-global клиента никогда не 0, но в mesh-фазе 3
     * это место надо перепроверить (хост как обычный пир). */
    gNetworkType = NT_CLIENT;
    set_self(0);
    CHECK_EQ_U32(network_global_index_from_local(0), 0, "degenerate self=0: local 0 -> 0");
    CHECK_EQ_U32(network_global_index_from_local(1), 0, "degenerate self=0: local 1 -> 0 (collision, baseline)");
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
    test_client_self_zero_degenerate();
    test_null_local();
    return harness_finish("mapping");
}
