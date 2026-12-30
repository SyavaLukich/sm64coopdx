/* XFAIL (фаза 0, baseline): известный баг network_forget_all_reliable.
 *
 * В packet_reliable.c функция network_forget_all_reliable удаляет
 * remove_node_from_list(head) вместо remove_node_from_list(node):
 * при смеси keepSendingAfterDisconnect и обычных пакетов удаляются
 * не те узлы (в частности, keepSending-пакет теряется, а обычный остаётся).
 *
 * Этот harness ОЖИДАЕТСЯ падающим на текущем коде. run.sh трактует
 * его падение как подтверждённый baseline-баг (не регрессию).
 * Исправление — в фазе 3 плана P2P, после этого тест должен стать
 * обычным зелёным (перенести проверку в harness_reliable.c).
 */
#include <stdio.h>
#include <string.h>
#include "harness_common.h"
#include "pc/network/network.h"

static struct Packet sPkt;

static u16 remember(u8 localIndex, bool keepSendingAfterDisconnect) {
    packet_init(&sPkt, PACKET_CHAT, true, PLMT_NONE);
    sPkt.localIndex = localIndex;
    sPkt.sent = false;
    sPkt.keepSendingAfterDisconnect = keepSendingAfterDisconnect;
    u32 payload = 0x1234;
    packet_write(&sPkt, &payload, sizeof(payload));
    network_remember_reliable(&sPkt);
    return sPkt.seqId;
}

int main(void) {
    memset(gNetworkPlayers, 0, sizeof(gNetworkPlayers));
    gNetworkPlayers[0].globalIndex = 0;
    gNetworkPlayerLocal = &gNetworkPlayers[0];
    gNetworkPlayers[1].ping = 0;
    harness_set_clock(1000.0f);
    harness_reset_captures();

    u16 seqKeep = remember(1, true);   /* A: keep — должен выжить */
    u16 seqB = remember(1, false);     /* B: обычный — должен быть забыт */
    u16 seqC = remember(1, false);     /* C: обычный — должен быть забыт */

    network_forget_all_reliable();

    harness_set_clock(1010.0f);
    network_update_reliable();
    printf("info: after forget_all, resends=%d lastSeqId=%u (keep packet seqId=%u)\n",
           harness_send_to_count, harness_last_send_seq_id, seqKeep);
    CHECK_EQ_U32(harness_send_to_count, 1, "exactly the keepSending packet remains");
    CHECK_EQ_U32(harness_last_send_seq_id, seqKeep, "survivor is the keepSending packet");

    /* cleanup от утечек: ACK'аем все seqId (ACK несуществующего — no-op),
     * так тест останется зелёным и после исправления бага. */
    u16 allSeqs[3] = { seqKeep, seqB, seqC };
    for (int i = 0; i < 3; i++) {
        struct Packet ackTx;
        packet_init(&ackTx, PACKET_ACK, false, PLMT_NONE);
        packet_write(&ackTx, &allSeqs[i], sizeof(allSeqs[i]));
        struct Packet ackRx;
        harness_wire_to_rx(&ackRx, &ackTx);
        packet_initial_read(&ackRx);
        network_receive_ack(&ackRx);
    }
    return harness_finish("reliable_bug (xfail)");
}
