/* CBMC-модель маппинга local<->global из network_utils.c.
 * Функции скопированы дословно, self-global параметризован
 * (в настоящем коде это gNetworkPlayerLocal->globalIndex).
 *
 * Свойства:
 *  - NT_SERVER: обе функции — тождество.
 *  - NT_CLIENT при self в 1..15: local->global->local и
 *    global->local->global — тождество для всех индексов 0..15.
 *    (self==0 вырожден: даёт коллизию local 0/1 -> global 0,
 *    этот случай зафиксирован как baseline в harness_mapping.c
 *    и здесь исключён assume'ом.)
 * Ожидается: VERIFICATION SUCCESSFUL.
 */
#include <stdint.h>

#define MAX_PLAYERS 16

static uint8_t global_from_local(uint8_t localIndex, uint8_t selfGlobal, int isServer) {
    if (isServer) { return localIndex; }
    if (localIndex == 0) { return selfGlobal; } // me
    if (localIndex == 1) { return 0; }          // server
    return localIndex - ((localIndex <= selfGlobal) ? 1 : 0);
}

static uint8_t local_from_global(uint8_t globalIndex, uint8_t selfGlobal, int isServer) {
    if (isServer) { return globalIndex; }
    if (selfGlobal == globalIndex) { return 0; } // me
    if (globalIndex == 0) { return 1; }          // server
    return globalIndex + ((globalIndex < selfGlobal) ? 1 : 0);
}

int main(void) {
    /* NT_SERVER: тождество */
    for (uint8_t i = 0; i < MAX_PLAYERS; i++) {
        __CPROVER_assert(global_from_local(i, 0, 1) == i, "server: global_from_local identity");
        __CPROVER_assert(local_from_global(i, 0, 1) == i, "server: local_from_global identity");
    }

    /* NT_CLIENT: биекция при self в 1..15 (0 — хост, клиент им быть не может) */
    uint8_t self;
    __CPROVER_assume(self >= 1 && self < MAX_PLAYERS);

    __CPROVER_assert(global_from_local(0, self, 0) == self, "client: local 0 is self");
    __CPROVER_assert(global_from_local(1, self, 0) == 0, "client: local 1 is server/global 0");
    __CPROVER_assert(local_from_global(self, self, 0) == 0, "client: self global maps to local 0");
    __CPROVER_assert(local_from_global(0, self, 0) == 1, "client: global 0 maps to local 1");

    for (uint8_t l = 0; l < MAX_PLAYERS; l++) {
        uint8_t g = global_from_local(l, self, 0);
        __CPROVER_assert(g < MAX_PLAYERS, "client: global index in range");
        __CPROVER_assert(local_from_global(g, self, 0) == l, "client: local->global->local identity");
    }
    for (uint8_t g = 0; g < MAX_PLAYERS; g++) {
        uint8_t l = local_from_global(g, self, 0);
        __CPROVER_assert(l < MAX_PLAYERS, "client: local index in range");
        __CPROVER_assert(global_from_local(l, self, 0) == g, "client: global->local->global identity");
    }
    return 0;
}
