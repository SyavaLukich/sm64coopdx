/* XFAIL (фаза 0, baseline): известный OOB в packet_ordered_add.
 *
 * packet_ordered.c: `if (globalId > MAX_PLAYERS) return;` пропускает
 * globalId == MAX_PLAYERS (16), после чего orderedPacketTable[16]
 * пишет за пределы массива из 16 элементов (индексы 0..15) —
 * global-buffer-overflow, ловится ASan'ом.
 *
 * Этот harness ОЖИДАЕТСЯ падающим (abort от ASan) на текущем коде.
 * run.sh трактует падение как подтверждённый baseline-баг.
 * Исправление (globalId >= MAX_PLAYERS) — фаза 3 плана P2P;
 * в packet_ordered_clear/clear_table та же проверка `> MAX_PLAYERS`.
 */
#include <stdio.h>
#include <string.h>
#include "harness_common.h"
#include "pc/network/network.h"

int main(void) {
    struct Packet p;
    memset(&p, 0, sizeof(p));
    p.packetType = PACKET_AREA;
    p.orderedFromGlobalId = MAX_PLAYERS; /* 16: проходит проверку `> MAX_PLAYERS` */
    p.orderedGroupId = 1;
    p.orderedSeqId = 1;

    printf("info: adding ordered packet with fromGlobalId == MAX_PLAYERS (%d)...\n", MAX_PLAYERS);
    fflush(stdout);
    packet_ordered_add(&p); /* здесь должен случиться OOB/abort */

    printf("info: survived (processed_count=%d)\n", harness_processed_count);
    CHECK_EQ_U32(harness_processed_count, 0, "packet from MAX_PLAYERS must be dropped, not processed");
    packet_ordered_clear_all();
    return harness_finish("ordered_oob (xfail)");
}
