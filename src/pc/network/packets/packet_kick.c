#include <stdio.h>
#include "../network.h"
#include "pc/debuglog.h"
#include "pc/djui/djui.h"
#include "pc/utils/misc.h"

f32 sLastReconnectTime = -9999999;
f32 sLastNotifyTime = -9999999;

void network_send_kick(u8 localIndex, enum KickReasonType kickReason) {
    u8 kickReasonType = kickReason;
    struct Packet p = { 0 };
    packet_init(&p, PACKET_KICK, true, PLMT_NONE);
    p.keepSendingAfterDisconnect = (kickReason == EKT_REJOIN);
    packet_write(&p, &kickReasonType, sizeof(u8));
    network_send_to(localIndex, &p);

    // P2P phase 4: the host also tells everyone the kicked peer is gone,
    // so peers drop it immediately instead of on liveness timeout.
    if (gNetworkType == NT_HOST && localIndex != 0 && localIndex < MAX_PLAYERS
        && gNetworkPlayers[localIndex].connected) {
        network_send_peer_left(gNetworkPlayers[localIndex].globalIndex);
    }
}

void network_receive_kick(struct Packet* p) {
    if (gNetworkType != NT_PEER) {
        LOG_ERROR("Kicking non-client... refuse!");
        return;
    }

    // P2P phase 3: only the host may kick (phase 8: whoever the current
    // host is, not necessarily globalIndex 0). Before anyone is
    // connected (join handshake) kicks are still accepted, as before.
    bool fromHost = (p->localIndex != UNKNOWN_LOCAL_INDEX
        && network_global_index_from_local(p->localIndex) == network_host_global_index());
    if (!fromHost && network_player_any_connected()) {
        LOG_ERROR("Kick came from non-host... refuse!");
        return;
    }

    u8 kickReasonType;
    packet_read(p, &kickReasonType, sizeof(u8));
    enum KickReasonType kickReason = kickReasonType;

    f32 now = clock_elapsed();
    if ((now - sLastNotifyTime) > 3) {
        sLastNotifyTime = now;
        switch (kickReason) {
            case EKT_FULL_PARTY: djui_popup_create(DLANG(NOTIF, DISCONNECT_FULL),   1); break;
            case EKT_KICKED:     djui_popup_create(DLANG(NOTIF, DISCONNECT_KICK),   1); break;
            case EKT_BANNED:     djui_popup_create(DLANG(NOTIF, DISCONNECT_BAN),    1); break;
            default:             djui_popup_create(DLANG(NOTIF, DISCONNECT_CLOSED), 1); break;
        }
    }

    if (kickReason == EKT_REJOIN) {
        if ((now - sLastReconnectTime) > 3) {
            sLastReconnectTime = now;
            network_reconnect_begin();
            djui_popup_create(DLANG(NOTIF, DISCONNECT_REJOIN), 1);
        }
    } else {
        network_shutdown(false, false, false, false);
    }
}
