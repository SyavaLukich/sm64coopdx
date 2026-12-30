#ifndef P2P_TEST_COMMON_H
#define P2P_TEST_COMMON_H

/* Общий стаб-рантайм для harness'ов фазы 0: глобалы игры,
 * фейковые часы, перехват network_send_to / packet_process
 * и простая hmap-реализация для sync_object.c.
 */

#include <PR/ultratypes.h>
#include <stdbool.h>
#include "pc/network/network.h" /* struct Packet, gNetworkPlayers... */

/* В network_player.h массив объявлен без размера (extern ... []),
 * из-за чего sizeof(gNetworkPlayers) в harness'ах не работает.
 * Повторное объявление с размером — легально и чинит sizeof. */
extern struct NetworkPlayer gNetworkPlayers[MAX_PLAYERS];

/* --- фейковые часы (clock_elapsed в harness_common.c) --- */
void harness_set_clock(f32 t);
f32 harness_get_clock(void);

/* --- перехват network_send_to (стаб в harness_common.c) --- */
extern int harness_send_to_count;
extern u8 harness_last_send_local_index;
extern int harness_last_send_packet_type;
extern u16 harness_last_send_seq_id;
extern int harness_ack_count;      /* сколько PACKET_ACK ушло через network_send_to */
extern u16 harness_last_ack_seq_id;

/* --- перехват packet_process (стаб в harness_common.c) --- */
#define HARNESS_MAX_PROCESSED 128
extern int harness_processed_count;
extern u8 harness_processed_from[HARNESS_MAX_PROCESSED];
extern u16 harness_processed_group[HARNESS_MAX_PROCESSED];
extern u16 harness_processed_seq[HARNESS_MAX_PROCESSED];
extern int harness_processed_type[HARNESS_MAX_PROCESSED];
extern u8 harness_processed_marker[HARNESS_MAX_PROCESSED]; /* buffer[1] пакета */

void harness_reset_captures(void);

/* --- мини-фреймворк проверок --- */
extern int harness_checks;
extern int harness_failures;

#define CHECK(cond, msg) do { \
    harness_checks++; \
    if (!(cond)) { harness_failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg)); } \
} while (0)

#define CHECK_EQ_U32(actual, expected, msg) do { \
    u32 _a = (u32)(actual), _e = (u32)(expected); \
    harness_checks++; \
    if (_a != _e) { harness_failures++; printf("FAIL %s:%d: %s (got %u, want %u)\n", __FILE__, __LINE__, (msg), _a, _e); } \
} while (0)

/* Печатает итог, возвращает 0 при успехе, 1 при провале. */
int harness_finish(const char* name);

/* Удобный помощник: собрать "принятый" пакет из отправленного,
 * как это делает network_receive (cursor = 3, см. network.c:420). */
void harness_wire_to_rx(struct Packet* rx, struct Packet* tx);

#endif
