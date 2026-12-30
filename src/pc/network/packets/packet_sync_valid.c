#include <stdio.h>
#include "../network.h"
#include "pc/lua/smlua_hooks.h"
//#define DISABLE_MODULE_LOG 1
#include "pc/debuglog.h"

void network_send_sync_valid(struct NetworkPlayer* toNp, s16 courseNum, s16 actNum, s16 levelNum, s16 areaIndex) {
    bool wasSyncValid = (toNp->currLevelSyncValid && toNp->currAreaSyncValid);

    // set the NetworkPlayers sync valid
    toNp->currLevelSyncValid = true;
    toNp->currAreaSyncValid  = true;

    if (toNp == gNetworkPlayerLocal) {
        // marking ourselves sync valid locally: P2P phase 3 also applies to
        // peers (previously only the host could be its own sync target)
        gNetworkAreaSyncing = false;

        // call hooks
        if (!wasSyncValid) {
            network_player_update_course_level(toNp, courseNum, actNum, levelNum, areaIndex);
            smlua_call_event_hooks(HOOK_ON_SYNC_VALID);
        }
        return;
    }

    u8 myGlobalIndex = gNetworkPlayerLocal->globalIndex;
    u8 forGlobalIndex = toNp->globalIndex;
    struct Packet p = { 0 };
    packet_init(&p, PACKET_SYNC_VALID, true, PLMT_NONE);
    packet_write(&p, &courseNum,      sizeof(s16));
    packet_write(&p, &actNum,         sizeof(s16));
    packet_write(&p, &levelNum,       sizeof(s16));
    packet_write(&p, &areaIndex,      sizeof(s16));
    packet_write(&p, &myGlobalIndex,  sizeof(u8));
    packet_write(&p, &forGlobalIndex, sizeof(u8));
    // P2P phase 3: sent directly to the target peer (no inform-server detour)
    network_send_to(toNp->localIndex, &p);

    LOG_INFO("tx sync valid");
}

void network_receive_sync_valid(struct Packet* p) {
    s16 courseNum, actNum, levelNum, areaIndex;
    u8 fromGlobalIndex, forGlobalIndex;
    packet_read(p, &courseNum, sizeof(s16));
    packet_read(p, &actNum,    sizeof(s16));
    packet_read(p, &levelNum,  sizeof(s16));
    packet_read(p, &areaIndex, sizeof(s16));
    packet_read(p, &fromGlobalIndex, sizeof(u8));
    packet_read(p, &forGlobalIndex, sizeof(u8));

    LOG_INFO("rx sync valid: from global %d, for global %d", fromGlobalIndex, forGlobalIndex);

    // anti spoof: sender must be the player it claims to be
    if (packet_spoofed(p, fromGlobalIndex)) {
        LOG_ERROR("rx spoofed sync valid");
        return;
    }

    bool isOurSyncValid = (forGlobalIndex == gNetworkPlayerLocal->globalIndex);
    if (isOurSyncValid) {
        extern s16 gCurrCourseNum, gCurrActStarNum, gCurrLevelNum, gCurrAreaIndex;
        if (courseNum != gCurrCourseNum || actNum != gCurrActStarNum || levelNum != gCurrLevelNum || (areaIndex != gCurrAreaIndex && areaIndex != -1)) {
            LOG_ERROR("rx sync valid: received an improper location");
            return;
        }
    }

    struct NetworkPlayer* np = network_player_from_global_index(forGlobalIndex);
    if (np == NULL || np->localIndex == UNKNOWN_LOCAL_INDEX || !np->connected) {
        LOG_ERROR("Receiving sync valid from inactive player!");
        return;
    }

    bool wasSyncValid = (np->currLevelSyncValid && np->currAreaSyncValid);
    np->currLevelSyncValid = true;
    np->currAreaSyncValid = true;

    if (isOurSyncValid && !wasSyncValid) {
        network_player_update_course_level(np, courseNum, actNum, levelNum, areaIndex);
        smlua_call_event_hooks(HOOK_ON_SYNC_VALID);
    }

    // P2P phase 3: no server mediation — the sender addressed us directly,
    // and the player we just marked sync valid is the target itself.

    // we're no longer syncing
    gNetworkAreaSyncing = false;
}
