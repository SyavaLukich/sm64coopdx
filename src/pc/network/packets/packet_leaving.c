#include <stdio.h>
#include "../network.h"
#include "pc/debuglog.h"

/* P2P phase 3: leaving announcements are mesh-broadcast — every peer tells
 * everyone directly (no detour through the host). The packet carries the
 * globalIndex of the player who left: ourselves on shutdown, or (host
 * only) a peer whose departure the host detected. */

void network_send_leaving(u8 globalIndex) {
    struct Packet p = { 0 };
    packet_init(&p, PACKET_LEAVING, true, PLMT_NONE);
    packet_write(&p, &globalIndex, sizeof(u8));
    network_send(&p);
    LOG_INFO("Sending leaving event for %d", globalIndex);
}

void network_receive_leaving(struct Packet* p) {
    u8 globalIndex = 0;
    packet_read(p, &globalIndex, sizeof(u8));

    /* Accept announcements about the sender itself, plus host announcements
     * about other peers. Anything else is refused: a random peer must not
     * be able to disconnect someone else. (Unknown senders were already
     * refused in packet_receive: PACKET_LEAVING is not allowlisted.) */
    u8 senderGlobalIndex = network_global_index_from_local(p->localIndex);
    if (globalIndex != senderGlobalIndex && senderGlobalIndex != network_host_global_index()) {
        LOG_ERROR("Leaving for %d came from non-host peer %d... refuse!", globalIndex, senderGlobalIndex);
        return;
    }

    LOG_INFO("Received leaving event for %d", globalIndex);
    network_player_disconnected(globalIndex);
}
