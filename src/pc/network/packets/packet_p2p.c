#include <stdio.h>
#include "../network.h"
#include "../p2p/p2p.h"
#define DISABLE_MODULE_LOG 1
#include "pc/debuglog.h"

/* Hole-punching пакеты NS_P2P-транспорта (фаза 2, docs/p2p_plan.md §3).
 * PUNCH: «я здесь, мой endpoint в source-адресе, прими меня»;
 * PUNCH_ACK: подтверждение + авторитетный sessionToken отправителя.
 * Не reliable: потеря компенсируется периодическим ретрансмитом из update(). */

static void network_send_punch_packet(u8 localIndex, enum PacketType packetType, u64 token) {
    struct Packet p = { 0 };
    packet_init(&p, packetType, false, PLMT_NONE);
    /* destGlobalId — только validation hint для получателя (фаза 1):
     * выставляем глобальный индекс адресата, слоту 0 соответствует хост. */
    if (localIndex < MAX_PLAYERS) {
        p.destGlobalId = gNetworkPlayers[localIndex].globalIndex;
    } else {
        p.destGlobalId = PACKET_DESTINATION_HOST;
    }
    packet_write(&p, &token, sizeof(u64));
    network_send_to(localIndex, &p);
}

void network_send_punch(u8 localIndex) {
    network_send_punch_packet(localIndex, PACKET_P2P_PUNCH, p2p_punch_token(localIndex));
    LOG_INFO("sending punch to %d", localIndex);
}

void network_send_punch_ack(u8 localIndex) {
    network_send_punch_packet(localIndex, PACKET_P2P_PUNCH_ACK, p2p_ack_token(localIndex));
    LOG_INFO("sending punch ack to %d", localIndex);
}

void network_receive_punch(struct Packet* p) {
    u64 token = 0;
    packet_read(p, &token, sizeof(u64));
    LOG_INFO("received punch from %d", p->localIndex);
    if (p2p_on_punch_received(p->localIndex, token)) {
        /* UNKNOWN — отправитель ещё не привязан к слоту (хост у клиента до
         * JOIN): отвечаем через слот 0, который транспорт роуыит на
         * endpoint ненавязанного собеседника (sHostAddr / sRxAddr). */
        u8 replyIndex = (p->localIndex < MAX_PLAYERS) ? p->localIndex : 0;
        network_send_punch_ack(replyIndex);
    }
}

void network_receive_punch_ack(struct Packet* p) {
    u64 token = 0;
    packet_read(p, &token, sizeof(u64));
    LOG_INFO("received punch ack from %d", p->localIndex);
    p2p_on_punch_ack_received(p->localIndex, token);
}
