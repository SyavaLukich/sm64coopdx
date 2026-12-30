/* Harness фазы 0: ordered-транспорт (groupId + seqId, переупорядочивание).
 * Линкует настоящий src/pc/network/packets/packet_ordered.c.
 * packet_process перехвачен стабом в harness_common.c и записывает
 * порядок обработки; маркер — байт buffer[1] пакета.
 */
#include <stdio.h>
#include <string.h>
#include "harness_common.h"
#include "pc/network/network.h"

static struct Packet sPkt;

static void add_packet(u8 fromGlobalId, u16 groupId, u16 seqId, u8 marker) {
    memset(&sPkt, 0, sizeof(sPkt));
    sPkt.packetType = PACKET_AREA;
    sPkt.orderedFromGlobalId = fromGlobalId;
    sPkt.orderedGroupId = groupId;
    sPkt.orderedSeqId = seqId;
    sPkt.buffer[0] = PACKET_AREA;
    sPkt.buffer[1] = marker;
    packet_ordered_add(&sPkt);
}

static void check_processed(int index, u16 groupId, u16 seqId, u8 marker, const char* msg) {
    harness_checks++;
    if (index >= harness_processed_count
        || harness_processed_group[index] != groupId
        || harness_processed_seq[index] != seqId
        || harness_processed_marker[index] != marker) {
        harness_failures++;
        printf("FAIL %s:%d: %s (processed_count=%d)\n", __FILE__, __LINE__, msg, harness_processed_count);
    }
}

static void setup(void) {
    packet_ordered_clear_all(); /* таблицы переживают тесты — сбрасываем */
    harness_set_clock(500.0f);
    harness_reset_captures();
}

static void test_in_order_and_reorder(void) {
    setup();
    /* seq 2 и 3 пришли раньше 1 — ни один не обрабатывается */
    add_packet(2, 9, 2, 0xA2);
    add_packet(2, 9, 3, 0xA3);
    CHECK_EQ_U32(harness_processed_count, 0, "out-of-order packets are buffered");

    /* пришёл seq 1 — обрабатываются 1,2,3 по порядку */
    add_packet(2, 9, 1, 0xA1);
    CHECK_EQ_U32(harness_processed_count, 3, "gap filled: three packets processed");
    check_processed(0, 9, 1, 0xA1, "processed[0] = seq1");
    check_processed(1, 9, 2, 0xA2, "processed[1] = seq2");
    check_processed(2, 9, 3, 0xA3, "processed[2] = seq3");

    /* дубли уже обработанных игнорируются */
    add_packet(2, 9, 2, 0xFF);
    CHECK_EQ_U32(harness_processed_count, 3, "already-processed seq ignored");

    /* разрыв: seq 5 буферизуется, дубль в списке игнорируется */
    add_packet(2, 9, 5, 0xA5);
    add_packet(2, 9, 5, 0xEE);
    CHECK_EQ_U32(harness_processed_count, 3, "duplicate buffered seq ignored");

    add_packet(2, 9, 4, 0xA4);
    CHECK_EQ_U32(harness_processed_count, 5, "seq4 arrival flushes seq4,seq5");
    check_processed(3, 9, 4, 0xA4, "processed[3] = seq4");
    check_processed(4, 9, 5, 0xA5, "processed[4] = seq5 (first copy kept)");
}

static void test_groups_and_senders_independent(void) {
    setup();
    add_packet(2, 9, 1, 0x91);
    add_packet(2, 10, 1, 0xA1); /* другая группа того же отправителя */
    add_packet(3, 9, 1, 0x31);  /* другой отправитель, та же группа */
    CHECK_EQ_U32(harness_processed_count, 3, "groups/senders are independent tables");
    check_processed(0, 9, 1, 0x91, "sender2 group9 processed");
    check_processed(1, 10, 1, 0xA1, "sender2 group10 processed");
    check_processed(2, 9, 1, 0x31, "sender3 group9 processed");

    /* задержка в одной группе не блокирует другую */
    add_packet(2, 10, 3, 0xA3);
    add_packet(2, 9, 2, 0x92);
    CHECK_EQ_U32(harness_processed_count, 4, "group9 seq2 processes despite group10 gap");
    check_processed(3, 9, 2, 0x92, "processed[3] = group9 seq2");
}

static void test_timeout_clears_table(void) {
    setup();
    /* Группа 77: seq5 буферизуется (processSeqId ждёт 1), lastReceived = 500 */
    add_packet(2, 77, 5, 0xAA);

    harness_set_clock(500.0f + 31.0f); /* > PACKET_ORDERED_TIMEOUT (30) */
    packet_ordered_update();

    /* Таблица сброшена: новый seq5 (маркер 0xBB) буферизуется заново,
     * а старый 0xAA забыт. seq1 обрабатывается сразу, но seq5 выйдет
     * только после seq2,3,4 — и с маркером 0xBB, не 0xAA. */
    add_packet(2, 77, 5, 0xBB);
    CHECK_EQ_U32(harness_processed_count, 0, "after timeout, seq5 buffered in fresh table");
    add_packet(2, 77, 1, 0xB1);
    CHECK_EQ_U32(harness_processed_count, 1, "seq1 processes; seq5 still waits for 2,3,4");
    add_packet(2, 77, 2, 0xB2);
    add_packet(2, 77, 3, 0xB3);
    add_packet(2, 77, 4, 0xB4);
    CHECK_EQ_U32(harness_processed_count, 5, "seq2..4 arrival flushes through seq5");
    check_processed(4, 77, 5, 0xBB, "processed seq5 is the NEW copy (old table was cleared)");
}

static void test_clear_table(void) {
    setup();
    add_packet(4, 55, 7, 0x77);
    packet_ordered_clear_table(4, 55);
    add_packet(4, 55, 1, 0x71);
    CHECK_EQ_U32(harness_processed_count, 1, "clear_table resets the group");
    check_processed(0, 55, 1, 0x71, "seq1 processes immediately after clear");
    /* seq7 старого поколения: теперь processSeqId=2, seq7 буферизуется, не обрабатывается */
    add_packet(4, 55, 7, 0x77);
    CHECK_EQ_U32(harness_processed_count, 1, "stale buffered seq not processed after clear");
}

static void test_global_id_at_max_dropped(void) {
    setup();
    /* Baseline-баг #2 фазы 0 исправлен в фазе 1: fromGlobalId == MAX_PLAYERS
     * дропается, а не пишет за пределы orderedPacketTable[16]. */
    add_packet(MAX_PLAYERS, 1, 1, 0xEE);
    CHECK_EQ_U32(harness_processed_count, 0, "fromGlobalId == MAX_PLAYERS dropped");
    packet_ordered_clear_table(MAX_PLAYERS, 1);
    packet_ordered_clear(MAX_PLAYERS);
    CHECK_EQ_U32(harness_processed_count, 0, "clear at MAX_PLAYERS is a safe no-op");
}

int main(void) {
    test_in_order_and_reorder();
    test_groups_and_senders_independent();
    test_timeout_clears_table();
    test_clear_table();
    test_global_id_at_max_dropped();
    packet_ordered_clear_all(); /* без утечек таблиц (ASan leak check) */
    return harness_finish("ordered");
}
