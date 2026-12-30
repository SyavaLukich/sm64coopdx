#include <stdio.h>
#include "network_utils.h"
#include "game/camera.h"
#include "game/level_update.h"
#include "game/mario_misc.h"
#include "pc/mods/mods.h"

/* Mesh index mapping (P2P phase 3): the host is globalIndex 0 and every
 * peer is localIndex 0 for itself. On peers the host occupies local slot 1,
 * remaining globals shift by one around the local player's globalIndex.
 * Same math as the old client/server split; the host identity mapping now
 * falls out of selfGlobalIndex == 0 instead of a gNetworkType branch.
 * (harness_mapping covers all self values 0..15.) */
u8 network_global_index_from_local(u8 localIndex) {
    if (gNetworkPlayerLocal == NULL) {
        // Local player not created yet (e.g. host during early init):
        // keep the historical identity fallback for the host role.
        return (gNetworkType == NT_SERVER) ? localIndex : UNKNOWN_GLOBAL_INDEX;
    }

    u8 selfGlobalIndex = gNetworkPlayerLocal->globalIndex;
    if (localIndex == 0) { return selfGlobalIndex; } // me
    if (selfGlobalIndex != 0 && localIndex == 1) { return 0; } // host

    return localIndex - ((localIndex <= selfGlobalIndex) ? 1 : 0);
}

u8 network_local_index_from_global(u8 globalIndex) {
    if (gNetworkPlayerLocal == NULL) {
        return (gNetworkType == NT_SERVER) ? globalIndex : UNKNOWN_LOCAL_INDEX;
    }

    u8 selfGlobalIndex = gNetworkPlayerLocal->globalIndex;
    if (selfGlobalIndex == globalIndex) { return 0; } // me
    if (globalIndex == 0 && selfGlobalIndex != 0) { return 1; } // host

    return globalIndex + ((globalIndex < selfGlobalIndex) ? 1 : 0);
}

bool network_is_server(void) {
    // Name kept for compatibility; means "we are the host (globalIndex 0)".
    return gNetworkType == NT_SERVER;
}

u8 network_host_local_index(void) {
    // P2P phase 4: single source of truth for "where is the host" —
    // 0 when hosting or before joining (transports route slot 0 to the
    // host endpoint pre-join), the host's slot after joining.
    u8 localIndex = network_local_index_from_global(0);
    return (localIndex == UNKNOWN_LOCAL_INDEX) ? 0 : localIndex;
}

bool network_is_moderator(void) {
    return gNetworkPlayers[0].moderator;
}

u8* network_get_player_text_color(u8 localIndex) {
    if (localIndex >= MAX_PLAYERS) { localIndex = 0; }

    struct NetworkPlayer* np = &gNetworkPlayers[localIndex];
    static u8 sTextRgb[3] = { 0 };
    for (int i = 0; i < 3; i++) {
        sTextRgb[i] = 127 + np->overridePalette.parts[CAP][i] / 2;
    }

    return sTextRgb;
}

const char* network_get_player_text_color_string(u8 localIndex) {
    if (localIndex >= MAX_PLAYERS) { localIndex = 0; }
    u8* rgb = network_get_player_text_color(localIndex);
    static char sColorString[10] = { 0 };
    snprintf(sColorString, 10, "\\#%02x%02x%02x\\", rgb[0], rgb[1], rgb[2]);
    return sColorString;
}

extern s16 gMenuMode;
bool network_check_singleplayer_pause(void) {
    return ((gMenuMode != -1) || (gCameraMovementFlags & CAM_MOVE_PAUSE_SCREEN)) &&
        !gDjuiInPlayerMenu && network_player_connected_count() == 1 && mods_get_all_pausable();
}

const char* network_discord_id_from_local_index(u8 localIndex) {
    if (localIndex >= MAX_PLAYERS) { return "0"; }
    return gNetworkPlayers[localIndex].discordId;
}
