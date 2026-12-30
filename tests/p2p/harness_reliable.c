/* Harness фазы 0: reliable-транспорт (seqId/ACK/resend).
 * Линкует настоящие packet_reliable.c + packet_read_write.c.
 * Время — фейковые часы из harness_common.c.
 */
#include <stdio.h>
#include <string.h>
#include "harness_common.h"
#include "pc/network/network.h"

static struct Packet sPkt;

static void setup(void) {
    memset(gNetworkPlayers, 0, sizeof(gNetworkPlayers));
    gNetworkPlayers[0].globalIndex = 0;
    gNetworkPlayerLocal = &gNetworkPlayers[0];
    gNetworkPlayerServer = &gNetworkPlayers[1];
    gNetworkPlayers[1].localIndex = 1;
    gNetworkPlayers[1].ping = 0;
    gNetworkPlayers[2].ping = 0;
    harness_set_clock(1000.0f);
    harness_reset_captures();
}

static void ack_seq(u16 seq);

static void make_reliable(u8 localIndex, enum PacketType type) {
    packet_init(&sPkt, type, true, PLMT_NONE);
    sPkt.localIndex = localIndex;
    sPkt.sent = false;
    u32 payload = 0xABCD1234;
    packet_write(&sPkt, &payload, sizeof(payload));
    network_remember_reliable(&sPkt);
}

/* Убрать узел из reliable-списка через ACK (корректная очистка keepSending-узлов). */
static void ack_seq(u16 seq) {
    struct Packet ackTx;
    packet_init(&ackTx, PACKET_ACK, false, PLMT_NONE);
    packet_write(&ackTx, &seq, sizeof(seq));
    struct Packet ackRx;
    harness_wire_to_rx(&ackRx, &ackTx);
    packet_initial_read(&ackRx);
    network_receive_ack(&ackRx);
}

static void test_remember_ack_resend(void) {
    setup();
    make_reliable(1, PACKET_CHAT);
    u16 seq = sPkt.seqId;
    CHECK(seq != 0, "reliable packet has nonzero seqId");

    network_update_reliable();
    CHECK_EQ_U32(harness_send_to_count, 0, "no resend immediately after remember");

    harness_set_clock(1000.05f);
    network_update_reliable();
    CHECK_EQ_U32(harness_send_to_count, 0, "no resend before resend interval (0.07s)");

    harness_set_clock(1001.0f);
    network_update_reliable();
    CHECK_EQ_U32(harness_send_to_count, 1, "resend after interval");
    CHECK_EQ_U32(harness_last_send_local_index, 1, "resend goes to remembered localIndex");
    CHECK_EQ_U32(harness_last_send_seq_id, seq, "resend keeps same seqId");

    /* ACK от получателя: собираем ACK-пакет как на приёме */
    struct Packet ackTx;
    packet_init(&ackTx, PACKET_ACK, false, PLMT_NONE);
    packet_write(&ackTx, &seq, sizeof(seq));
    struct Packet ackRx;
    harness_wire_to_rx(&ackRx, &ackTx);
    CHECK(packet_initial_read(&ackRx) == TRUE, "ack initial_read ok");
    network_receive_ack(&ackRx);

    harness_set_clock(1010.0f);
    network_update_reliable();
    CHECK_EQ_U32(harness_send_to_count, 1, "ACKed packet is not resent");

    /* сеть_send_ack: успешный ref... проверяем генерацию ACK стабом отправки */
    struct Packet inPkt;
    packet_init(&inPkt, PACKET_CHAT, true, PLMT_NONE);
    network_send_ack(&inPkt);
    CHECK_EQ_U32(harness_ack_count, 1, "network_send_ack sends one ACK");
    CHECK_EQ_U32(harness_last_ack_seq_id, inPkt.seqId, "ACK carries the packet seqId");
}

static void test_send_ack_unreliable_noop(void) {
    setup();
    struct Packet p;
    packet_init(&p, PACKET_CHAT, false, PLMT_NONE);
    network_send_ack(&p);
    CHECK_EQ_U32(harness_ack_count, 0, "no ACK for unreliable packet (seqId 0)");
}

static void test_resend_exhaustion(void) {
    setup();
    make_reliable(1, PACKET_CHAT);

    /* Каждый update после длинного интервала = один resend,
     * пока sendAttempts не достигнет MAX_RESEND_ATTEMPTS (15):
     * попыток было 1 (remember), значит resend'ов будет 14,
     * после чего узел удаляется из списка. */
    for (int i = 0; i < 40; i++) {
        harness_set_clock(1000.0f + (f32)(i + 1) * 10.0f);
        network_update_reliable();
    }
    printf("info: resends before giving up = %d (expected 14 = 15 attempts - 1 initial)\n",
           harness_send_to_count);
    CHECK_EQ_U32(harness_send_to_count, 14, "gives up after MAX_RESEND_ATTEMPTS");

    int before = harness_send_to_count;
    harness_set_clock(5000.0f);
    network_update_reliable();
    CHECK_EQ_U32(harness_send_to_count, before, "dropped packet never resent again");
}

static void test_forget_from_and_all(void) {
    setup();
    make_reliable(1, PACKET_CHAT);
    u16 seqLocal1a = sPkt.seqId;
    make_reliable(2, PACKET_CHAT);
    make_reliable(1, PACKET_CHAT);

    network_forget_all_reliable_from(1);
    harness_set_clock(1010.0f);
    network_update_reliable();
    CHECK_EQ_U32(harness_send_to_count, 1, "only the other peer's packet remains after forget_from");
    CHECK_EQ_U32(harness_last_send_local_index, 2, "surviving resend goes to local 2");
    CHECK(harness_last_send_seq_id != seqLocal1a, "surviving packet is not the forgotten one");

    network_forget_all_reliable();
    harness_reset_captures();
    harness_set_clock(1020.0f);
    network_update_reliable();
    CHECK_EQ_U32(harness_send_to_count, 0, "forget_all empties the list");
}

static void test_keep_sending_survives_single(void) {
    setup();
    make_reliable(1, PACKET_CHAT);
    network_forget_all_reliable();
    harness_set_clock(1010.0f);
    network_update_reliable();
    CHECK_EQ_U32(harness_send_to_count, 0, "forget_all removes the only (non-keep) packet");
}

static void test_keep_sending_packet_survives(void) {
    setup();
    packet_init(&sPkt, PACKET_JOIN_REQUEST, true, PLMT_NONE);
    sPkt.localIndex = 1;
    sPkt.sent = false;
    sPkt.keepSendingAfterDisconnect = true;
    network_remember_reliable(&sPkt);

    network_forget_all_reliable_from(1);
    harness_set_clock(1010.0f);
    network_update_reliable();
    CHECK_EQ_U32(harness_send_to_count, 1, "keepSendingAfterDisconnect survives forget_from");

    /* cleanup через ACK: forget_all* keepSending-узлы не трогают, а утечка — фейл ASan */
    ack_seq(sPkt.seqId);
}

static void test_forget_all_keep_mix(void) {
    setup();
    /* Регрессия на baseline-баг #1 фазы 0 (исправлен в фазе 1):
     * forget_all должен удалять именно !keepSending узлы, а не head по очереди. */
    packet_init(&sPkt, PACKET_CHAT, true, PLMT_NONE);
    sPkt.localIndex = 1;
    sPkt.sent = false;
    sPkt.keepSendingAfterDisconnect = true;
    network_remember_reliable(&sPkt);
    u16 seqKeep = sPkt.seqId;
    make_reliable(1, PACKET_CHAT);
    make_reliable(1, PACKET_CHAT);

    network_forget_all_reliable();
    harness_set_clock(1010.0f);
    network_update_reliable();
    CHECK_EQ_U32(harness_send_to_count, 1, "forget_all keeps only the keepSending packet");
    CHECK_EQ_U32(harness_last_send_seq_id, seqKeep, "survivor is the keepSending packet");
    ack_seq(seqKeep);
}

static void test_unreliable_not_remembered(void) {
    setup();
    packet_init(&sPkt, PACKET_CHAT, false, PLMT_NONE);
    sPkt.localIndex = 1;
    sPkt.sent = false;
    network_remember_reliable(&sPkt);
    harness_set_clock(1010.0f);
    network_update_reliable();
    CHECK_EQ_U32(harness_send_to_count, 0, "unreliable packets are never remembered/resent");
}

int main(void) {
    test_remember_ack_resend();
    test_send_ack_unreliable_noop();
    test_resend_exhaustion();
    test_forget_from_and_all();
    test_keep_sending_survives_single();
    test_keep_sending_packet_survives();
    test_forget_all_keep_mix();
    test_unreliable_not_remembered();
    return harness_finish("reliable");
}
