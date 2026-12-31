#include <stdio.h>
#include "../network.h"
#include "game/save_file.h"
#include "buffers/buffers.h"
#include "pc/debuglog.h"

extern u8 gSaveFileUsingBackupSlot;

/* P2P phase 5: the host is the save authority.
 * Peers send flag changes to the host only; the host applies them to its
 * save buffer and relays them to every other peer, so everyone's buffer
 * converges on the host's (which is also what a joiner gets via JOIN).
 * Previously flag packets were broadcast peer-to-peer, letting any peer
 * write flags into everyone's save directly. */

static bool save_set_flag_apply(s32 fileIndex, s32 courseIndex, u8 courseStars, u32 flags, u8 backupSlot) {
    if (fileIndex < 0 || fileIndex >= NUM_SAVE_FILES) {
        LOG_ERROR("Invalid fileIndex: %d", fileIndex);
        return false;
    }

    if (courseIndex < 0 || courseIndex >= COURSE_COUNT) {
        LOG_ERROR("Invalid courseIndex: %d", courseIndex);
        return false;
    }

    if (backupSlot > 1) {
        LOG_ERROR("Invalid backupSlot: %d", backupSlot);
        return false;
    }

    gSaveBuffer.files[fileIndex][backupSlot].courseStars[courseIndex] |= courseStars;
    gSaveBuffer.files[fileIndex][backupSlot].flags |= flags;
    gSaveFileModified = TRUE;
    return true;
}

static void save_set_flag_send_to(u8 localIndex, s32 fileIndex, s32 courseIndex, u8 courseStars, u32 flags, u8 backupSlot) {
    struct Packet p = { 0 };
    packet_init(&p, PACKET_SAVE_SET_FLAG, true, PLMT_NONE);
    packet_write(&p, &fileIndex,    sizeof(s32));
    packet_write(&p, &courseIndex,  sizeof(s32));
    packet_write(&p, &courseStars,  sizeof(u8));
    packet_write(&p, &flags,        sizeof(u32));
    packet_write(&p, &backupSlot,   sizeof(u8));
    network_send_to(localIndex, &p);
}

void network_send_save_set_flag(s32 fileIndex, s32 courseIndex, u8 courseStars, u32 flags) {
    if (gNetworkType == NT_HOST) {
        // host originating a change: apply locally, broadcast to all peers
        if (!save_set_flag_apply(fileIndex, courseIndex, courseStars, flags, gSaveFileUsingBackupSlot)) { return; }
        for (s32 i = 1; i < MAX_PLAYERS; i++) {
            if (gNetworkPlayers[i].connected) {
                save_set_flag_send_to((u8)i, fileIndex, courseIndex, courseStars, flags, gSaveFileUsingBackupSlot);
            }
        }
    } else {
        save_set_flag_send_to(network_host_local_index(), fileIndex, courseIndex, courseStars, flags, gSaveFileUsingBackupSlot);
    }
}

void network_receive_save_set_flag(struct Packet* p) {
    s32 fileIndex;
    s32 courseIndex;
    u8 courseStars;
    u32 flags;
    u8 backupSlot;
    packet_read(p, &fileIndex,   sizeof(s32));
    packet_read(p, &courseIndex, sizeof(s32));
    packet_read(p, &courseStars, sizeof(u8));
    packet_read(p, &flags,       sizeof(u32));
    packet_read(p, &backupSlot,  sizeof(u8));

    if (gNetworkType == NT_PEER) {
        // peers only accept flag pushes from the host
        if (network_global_index_from_local(p->localIndex) != network_host_global_index()) {
            LOG_ERROR("save set flag came from non-host... refuse!");
            return;
        }
    }

    if (!save_set_flag_apply(fileIndex, courseIndex, courseStars, flags, backupSlot)) { return; }

    if (gNetworkType == NT_HOST) {
        // relay the host-validated change to every other peer
        for (s32 i = 1; i < MAX_PLAYERS; i++) {
            if (gNetworkPlayers[i].connected && i != p->localIndex) {
                save_set_flag_send_to((u8)i, fileIndex, courseIndex, courseStars, flags, backupSlot);
            }
        }
    }
}
