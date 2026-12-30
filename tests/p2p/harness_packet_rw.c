/* Harness фазы 0: round-trip пакетного read/write.
 * Линкует настоящий src/pc/network/packets/packet_read_write.c.
 * Приём моделируется как в network_receive: cursor = 3.
 */
#include <stdio.h>
#include <string.h>
#include "harness_common.h"
#include "pc/network/network.h"
#include "game/area.h"

static struct Packet sTx;
static struct Packet sRx;

static void setup_local_player(u8 globalIndex) {
    memset(gNetworkPlayers, 0, sizeof(gNetworkPlayers));
    gNetworkPlayers[0].globalIndex = globalIndex;
    gNetworkPlayerLocal = &gNetworkPlayers[0];
}

static void test_round_trip_area(void) {
    gCurrCourseNum = 5; gCurrActStarNum = 2; gCurrLevelNum = 7; gCurrAreaIndex = 3;

    packet_init(&sTx, PACKET_CHAT, false, PLMT_AREA);
    CHECK(sTx.dataLength == 10, "PLMT_AREA header is (1+2+1+1) + (1+1+2+1) = 10 bytes");
    CHECK(!sTx.error && !sTx.writeError, "init AREA: no errors");

    u8 v8 = 0xAB; u16 v16 = 0xBEEF; u32 v32 = 0xDEADBEEF; s32 vs32 = -123456;
    f32 vf32 = 3.25f; u64 v64 = 0x1122334455667788ULL;
    u8 blob[5] = { 1, 2, 3, 4, 5 };
    packet_write(&sTx, &v8, sizeof(v8));
    packet_write(&sTx, &v16, sizeof(v16));
    packet_write(&sTx, &v32, sizeof(v32));
    packet_write(&sTx, &vs32, sizeof(vs32));
    packet_write(&sTx, &vf32, sizeof(vf32));
    packet_write(&sTx, &v64, sizeof(v64));
    packet_write(&sTx, blob, sizeof(blob));
    CHECK(!sTx.error && !sTx.writeError, "writes: no errors");

    packet_set_destination(&sTx, 7);
    packet_set_flags(&sTx);

    harness_wire_to_rx(&sRx, &sTx);
    u8 ret = packet_initial_read(&sRx);
    CHECK(ret == TRUE, "initial_read returns TRUE");
    CHECK_EQ_U32(sRx.packetType, PACKET_CHAT, "packetType round-trip");
    CHECK(sRx.levelAreaMustMatch && !sRx.levelMustMatch, "flags: levelAreaMustMatch");
    CHECK_EQ_U32(sRx.destGlobalId, 7, "destination round-trip");
    CHECK_EQ_U32(sRx.courseNum, 5, "courseNum round-trip");
    CHECK_EQ_U32(sRx.actNum, 2, "actNum round-trip");
    CHECK_EQ_U32(sRx.levelNum, 7, "levelNum round-trip");
    CHECK_EQ_U32(sRx.areaIndex, 3, "areaIndex round-trip");

    u8 r8 = 0; u16 r16 = 0; u32 r32 = 0; s32 rs32 = 0; f32 rf32 = 0; u64 r64 = 0;
    u8 rblob[5] = { 0 };
    packet_read(&sRx, &r8, sizeof(r8));
    packet_read(&sRx, &r16, sizeof(r16));
    packet_read(&sRx, &r32, sizeof(r32));
    packet_read(&sRx, &rs32, sizeof(rs32));
    packet_read(&sRx, &rf32, sizeof(rf32));
    packet_read(&sRx, &r64, sizeof(r64));
    packet_read(&sRx, rblob, sizeof(rblob));
    CHECK(!sRx.error, "reads: no error");
    CHECK_EQ_U32(r8, v8, "u8 round-trip");
    CHECK_EQ_U32(r16, v16, "u16 round-trip");
    CHECK_EQ_U32(r32, v32, "u32 round-trip");
    CHECK(rs32 == vs32, "s32 round-trip");
    CHECK(rf32 == vf32, "f32 round-trip");
    CHECK(r64 == v64, "u64 round-trip");
    CHECK(memcmp(rblob, blob, sizeof(blob)) == 0, "blob round-trip");
    CHECK_EQ_U32(sRx.cursor, sRx.dataLength, "cursor ends exactly at dataLength");
}

static void test_round_trip_level_and_none(void) {
    gCurrCourseNum = 9; gCurrActStarNum = 1; gCurrLevelNum = -2; gCurrAreaIndex = 4;

    packet_init(&sTx, PACKET_PLAYER, true, PLMT_LEVEL);
    u16 payload = 0x1234;
    packet_write(&sTx, &payload, sizeof(payload));
    harness_wire_to_rx(&sRx, &sTx);
    CHECK(packet_initial_read(&sRx) == TRUE, "LEVEL initial_read ok");
    CHECK(sRx.levelMustMatch && !sRx.levelAreaMustMatch, "flags: levelMustMatch");
    CHECK_EQ_U32(sRx.courseNum, 9, "LEVEL courseNum");
    CHECK(sRx.levelNum == -2, "LEVEL levelNum (s16 -2)");
    u16 rp = 0;
    packet_read(&sRx, &rp, sizeof(rp));
    CHECK_EQ_U32(rp, payload, "LEVEL payload round-trip");
    /* reliable: seqId пишется в buffer[1..2] и не равен 0 */
    u16 wireSeq = 0;
    memcpy(&wireSeq, &sTx.buffer[1], sizeof(wireSeq));
    CHECK(wireSeq != 0 && wireSeq == sTx.seqId, "reliable seqId on wire");

    packet_init(&sTx, PACKET_PLAYER, false, PLMT_NONE);
    harness_wire_to_rx(&sRx, &sTx);
    CHECK(packet_initial_read(&sRx) == TRUE, "NONE initial_read ok");
    CHECK(!sRx.levelMustMatch && !sRx.levelAreaMustMatch, "flags: PLMT_NONE -> no match flags");
    memcpy(&wireSeq, &sTx.buffer[1], sizeof(wireSeq));
    CHECK_EQ_U32(wireSeq, 0, "unreliable seqId on wire is 0");

    /* seqId инкрементируется между reliable-пакетами и пропускает 0 */
    packet_init(&sTx, PACKET_PLAYER, true, PLMT_NONE);
    u16 seq1 = sTx.seqId;
    packet_init(&sTx, PACKET_PLAYER, true, PLMT_NONE);
    CHECK(sTx.seqId == seq1 + 1, "reliable seqId increments by 1");
}

static void test_hash(void) {
    packet_init(&sTx, PACKET_CHAT, false, PLMT_NONE);
    const char* msg = "hello p2p";
    packet_write(&sTx, (void*)msg, 9);

    u32 h = packet_hash(&sTx);
    memcpy(&sTx.buffer[sTx.dataLength], &h, sizeof(h));
    /* На проводе лежат payload + 4 байта хэша; dataLength хэш не включает
     * (packet_decompress вычитает sizeof(u32)), поэтому копируем вручную. */
    memset(&sRx, 0, sizeof(sRx));
    memcpy(sRx.buffer, sTx.buffer, sTx.dataLength + sizeof(u32));
    sRx.dataLength = sTx.dataLength;
    sRx.cursor = 3;
    CHECK(packet_check_hash(&sRx), "hash valid after round-trip");

    sRx.buffer[5] ^= 0xFF;
    CHECK(!packet_check_hash(&sRx), "hash detects corrupted byte");
}

static void test_write_bounds(void) {
    packet_init(&sTx, PACKET_CHAT, false, PLMT_NONE);
    u8 byte = 0x41;
    for (int i = 0; i < PACKET_LENGTH * 2; i++) {
        packet_write(&sTx, &byte, sizeof(byte));
    }
    /* Baseline-баг packet_write: при переполнении SOFT_ASSERT делает return
     * ДО присваивания writeError=true, поэтому в non-DEVELOPMENT сборке
     * writeError никогда не выставляется: запись молча становится no-op,
     * cursor/dataLength замирают на границе. См. BASELINE.md #3. */
    CHECK(!sTx.writeError, "baseline: writeError NOT set on overflow (SOFT_ASSERT returns first)");
    CHECK(sTx.cursor < PACKET_LENGTH, "cursor never reaches PACKET_LENGTH");
    CHECK_EQ_U32(sTx.cursor, sTx.dataLength, "cursor == dataLength after filling");
    CHECK_EQ_U32(sTx.dataLength, PACKET_LENGTH - 1, "filling stops one byte before PACKET_LENGTH");
    CHECK(!sTx.error, "write overflow does not set read error");
    CHECK_EQ_U32(sTx.buffer[5], 0x41, "first payload byte intact");
    CHECK_EQ_U32(sTx.buffer[PACKET_LENGTH - 2], 0x41, "last written byte intact");
}

static void test_read_bounds(void) {
    packet_init(&sTx, PACKET_CHAT, false, PLMT_NONE);
    u8 b[4] = { 9, 8, 7, 6 };
    packet_write(&sTx, b, sizeof(b));
    harness_wire_to_rx(&sRx, &sTx);
    CHECK(packet_initial_read(&sRx) == TRUE, "read-bounds initial_read ok");

    u16 before = sRx.cursor;
    u8 big[PACKET_LENGTH];
    memset(big, 0, sizeof(big));
    packet_read(&sRx, big, PACKET_LENGTH); /* заведомо за границей */
    CHECK(sRx.error, "oversized read sets error");
    CHECK_EQ_U32(sRx.cursor, before, "failed read does not advance cursor");

    /* NULL-data guard'ы */
    sRx.error = false;
    packet_read(&sRx, NULL, 1);
    CHECK(sRx.error, "packet_read(NULL) sets error");

    struct Packet p2;
    packet_init(&p2, PACKET_CHAT, false, PLMT_NONE);
    packet_write(&p2, NULL, 4);
    CHECK(p2.error, "packet_write(NULL) sets error");
}

static void test_duplicate(void) {
    packet_init(&sTx, PACKET_OBJECT, true, PLMT_AREA);
    u32 payload = 0xCAFEBABE;
    packet_write(&sTx, &payload, sizeof(payload));

    struct Packet dup;
    packet_duplicate(&sTx, &dup);
    CHECK(dup.seqId != sTx.seqId && dup.seqId != 0, "duplicate gets fresh seqId");
    CHECK_EQ_U32(dup.dataLength, sTx.dataLength, "duplicate keeps dataLength");
    CHECK_EQ_U32(dup.cursor, dup.dataLength, "duplicate cursor == dataLength");
    CHECK(memcmp(&dup.buffer[3], &sTx.buffer[3], sTx.dataLength - 3) == 0,
          "duplicate payload identical except seqId bytes");
    u16 wireSeq = 0;
    memcpy(&wireSeq, &dup.buffer[1], sizeof(wireSeq));
    CHECK_EQ_U32(wireSeq, dup.seqId, "duplicate seqId written to wire bytes 1..2");
}

static void test_ordered_header(void) {
    setup_local_player(4);

    packet_ordered_begin();
    packet_init(&sTx, PACKET_LEVEL, false, PLMT_NONE);
    CHECK_EQ_U32(sTx.orderedFromGlobalId, 4, "orderedFromGlobalId from local player");
    CHECK(sTx.orderedGroupId != 0, "ordered group id assigned");
    packet_set_ordered_data(&sTx);
    CHECK_EQ_U32(sTx.orderedSeqId, 1, "first ordered packet gets seqId 1");
    u16 wireSeq = 0;
    memcpy(&wireSeq, &sTx.buffer[8], sizeof(wireSeq)); /* PACKET_ORDERED_SEQ_ID_OFFSET */
    CHECK_EQ_U32(wireSeq, 1, "ordered seqId written at offset 8");

    packet_init(&sRx, PACKET_AREA, false, PLMT_NONE);
    packet_set_ordered_data(&sRx);
    CHECK_EQ_U32(sRx.orderedSeqId, 2, "second ordered packet gets seqId 2");
    packet_ordered_end();

    /* Приём: initial_read должен разобрать ordered-поля из заголовка */
    /* Второй пакет лежит в sRx (seqId 2); копируем его в отдельный rx,
     * иначе harness_wire_to_rx(&x, &x) затёр бы источник. */
    struct Packet rxPkt;
    harness_wire_to_rx(&rxPkt, &sRx);
    CHECK(packet_initial_read(&rxPkt) == TRUE, "ordered initial_read ok");
    CHECK_EQ_U32(rxPkt.orderedFromGlobalId, 4, "rx orderedFromGlobalId");
    CHECK_EQ_U32(rxPkt.orderedSeqId, 2, "rx orderedSeqId");
    CHECK(rxPkt.orderedGroupId != 0, "rx orderedGroupId nonzero");
}

int main(void) {
    setup_local_player(0);
    test_round_trip_area();
    test_round_trip_level_and_none();
    test_hash();
    test_write_bounds();
    test_read_bounds();
    test_duplicate();
    test_ordered_header();
    return harness_finish("packet_rw");
}
