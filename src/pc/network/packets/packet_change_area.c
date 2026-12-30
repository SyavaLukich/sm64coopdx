#include <stdio.h>
#include "../network.h"
#include "level_table.h"
//#define DISABLE_MODULE_LOG 1
#include "pc/debuglog.h"

/* P2P phase 4: area changes are local-only, like level changes — no wire
 * packet, no host mediation (see packet_change_level.c). */

static void player_changed_area(struct NetworkPlayer *np, s16 courseNum, s16 actNum, s16 levelNum, s16 areaIndex) {
    // set NetworkPlayer variables
    np->currAreaSyncValid  = false;
    network_player_update_course_level(np, courseNum, actNum, levelNum, areaIndex);

    // find a NetworkPlayer at that area
    struct NetworkPlayer *npLevelAreaMatch = get_network_player_from_area(courseNum, actNum, levelNum, areaIndex);

    bool inCredits = (np->currActNum == 99);
    if (npLevelAreaMatch == NULL || inCredits) {
        // no NetworkPlayer in the level
        network_send_sync_valid(np, courseNum, actNum, levelNum, areaIndex);
        return;
    }

    // matching NetworkPlayer is client
    network_send_area_request(np, npLevelAreaMatch);
}

void network_send_change_area(void) {
    extern s16 gCurrCourseNum, gCurrActNum, gCurrActStarNum, gCurrLevelNum, gCurrAreaIndex;

    // override castle act to 0 to prevent instancing of the hub
    if (gCurrCourseNum == 0 && (gCurrLevelNum == LEVEL_CASTLE || gCurrLevelNum == LEVEL_CASTLE_GROUNDS || gCurrLevelNum == LEVEL_CASTLE_COURTYARD)) {
        if (gCurrActStarNum != 99) {
            gCurrActStarNum = 0;
            gCurrActNum = 0;
        }
    }

    if (gNetworkPlayerLocal == NULL) { return; }

    player_changed_area(gNetworkPlayerLocal, gCurrCourseNum, gCurrActStarNum, gCurrLevelNum, gCurrAreaIndex);
    LOG_INFO("tx change area (local)");
}
