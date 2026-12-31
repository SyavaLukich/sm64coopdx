#include <stdio.h>
#include "../network.h"
#include "game/save_file.h"
#include "buffers/buffers.h"
#include "pc/debuglog.h"

extern u8 gSaveFileUsingBackupSlot;

/* P2P phase 5: host is the save authority (see packet_save_set_flag.c). */

static bool save_remove_flag_apply(s32 fileIndex, s32 courseIndex, u8 courseStarsToRemove, u32 flagsToRemove, u8 backupSlot) {
    if (fileIndex < 0 || fileIndex >= NUM_SAVE_FILES) {
        LOG_ERROR("Invalid fileIndex: %d", fileIndex);
        return false;
    }

    if (courseIndex < -1 || courseIndex >= COURSE_COUNT) {
        LOG_ERROR("Invalid courseIndex: %d", courseIndex);
        return false;
    }

    if (backupSlot > 1) {
        LOG_ERROR("Invalid backupSlot: %d", backupSlot);
        return false;
    }

    // Remove the specified star flags and flags from the save data
    if (courseIndex == -1) {
        gSaveBuffer.files[fileIndex][backupSlot].flags &= ~flagsToRemove;
    } else {
        gSaveBuffer.files[fileIndex][backupSlot].courseStars[courseIndex] &= ~courseStarsToRemove;
    }

    gSaveFileModified = TRUE;
    return true;
}

static void save_remove_flag_send_to(u8 localIndex, s32 fileIndex, s32 courseIndex, u8 courseStarsToRemove, u32 flagsToRemove, u8 backupSlot) {
    struct Packet p = { 0 };
    packet_init(&p, PACKET_SAVE_REMOVE_FLAG, true, PLMT_NONE);
    packet_write(&p, &fileIndex,          sizeof(s32));
    packet_write(&p, &courseIndex,        sizeof(s32));
    packet_write(&p, &courseStarsToRemove, sizeof(u8));
    packet_write(&p, &flagsToRemove,      sizeof(u32));
    packet_write(&p, &backupSlot,         sizeof(u8));
    network_send_to(localIndex, &p);
}

void network_send_save_remove_flag(s32 fileIndex, s32 courseIndex, u8 courseStarsToRemove, u32 flagsToRemove) {
    if (gNetworkType == NT_HOST) {
        // host originating a change: apply locally, broadcast to all peers
        if (!save_remove_flag_apply(fileIndex, courseIndex, courseStarsToRemove, flagsToRemove, gSaveFileUsingBackupSlot)) { return; }
        for (s32 i = 1; i < MAX_PLAYERS; i++) {
            if (gNetworkPlayers[i].connected) {
                save_remove_flag_send_to((u8)i, fileIndex, courseIndex, courseStarsToRemove, flagsToRemove, gSaveFileUsingBackupSlot);
            }
        }
    } else {
        save_remove_flag_send_to(network_host_local_index(), fileIndex, courseIndex, courseStarsToRemove, flagsToRemove, gSaveFileUsingBackupSlot);
    }
}

void network_receive_save_remove_flag(struct Packet* p) {
    s32 fileIndex;
    s32 courseIndex;
    u8 courseStarsToRemove;
    u32 flagsToRemove;
    u8 backupSlot;
    packet_read(p, &fileIndex,          sizeof(s32));
    packet_read(p, &courseIndex,        sizeof(s32));
    packet_read(p, &courseStarsToRemove, sizeof(u8));
    packet_read(p, &flagsToRemove,      sizeof(u32));
    packet_read(p, &backupSlot,         sizeof(u8));

    if (gNetworkType == NT_PEER) {
        // peers only accept flag pushes from the host
        if (network_global_index_from_local(p->localIndex) != network_host_global_index()) {
            LOG_ERROR("save remove flag came from non-host... refuse!");
            return;
        }
    }

    if (!save_remove_flag_apply(fileIndex, courseIndex, courseStarsToRemove, flagsToRemove, backupSlot)) { return; }

    if (gNetworkType == NT_HOST) {
        // relay the host-validated change to every other peer
        for (s32 i = 1; i < MAX_PLAYERS; i++) {
            if (gNetworkPlayers[i].connected && i != p->localIndex) {
                save_remove_flag_send_to((u8)i, fileIndex, courseIndex, courseStarsToRemove, flagsToRemove, backupSlot);
            }
        }
    }
}
