#include <stdio.h>
#include "../network.h"
#include "level_table.h"
#include "pc/debuglog.h"

/* P2P phase 4: level changes are local-only. There is no wire packet and
 * no host mediation: the changing peer updates its own NetworkPlayer,
 * finds a sync-valid peer in the same level/area and requests the level
 * from them directly (or marks itself sync valid when nobody is there).
 * (Previously clients notified the server, which ran this same helper
 * on their behalf and brokered the level sync.) */

static void player_changed_level(struct NetworkPlayer *np, s16 courseNum, s16 actNum, s16 levelNum, s16 areaIndex) {
    // set NetworkPlayer variables
    np->currLevelSyncValid = false;
    np->currAreaSyncValid  = false;
    network_player_update_course_level(np, courseNum, actNum, levelNum, areaIndex);

    // find a NetworkPlayer around that location
    struct NetworkPlayer *npLevelAreaMatch = get_network_player_from_area(courseNum, actNum, levelNum, areaIndex);
    struct NetworkPlayer *npLevelMatch     = get_network_player_from_level(courseNum, actNum, levelNum);
    struct NetworkPlayer *npAny = (npLevelAreaMatch == NULL) ? npLevelMatch : npLevelAreaMatch;

    bool inCredits = (np->currActNum == 99);
    if (npAny == NULL || inCredits) {
        // no NetworkPlayer in the level
        network_send_sync_valid(np, courseNum, actNum, levelNum, areaIndex);
        return;
    }

    // matching NetworkPlayer is client
    if (npAny == npLevelAreaMatch) {
        network_send_level_area_request(np, npAny);
    } else {
        network_send_level_request(np, npAny);
    }
}

void network_send_change_level(void) {
    extern s16 gCurrCourseNum, gCurrActNum, gCurrActStarNum, gCurrLevelNum, gCurrAreaIndex;

    // override castle act to 0 to prevent instancing of the hub
    if (gCurrCourseNum == 0 && (gCurrLevelNum == LEVEL_CASTLE || gCurrLevelNum == LEVEL_CASTLE_GROUNDS || gCurrLevelNum == LEVEL_CASTLE_COURTYARD)) {
        if (gCurrActStarNum != 99) {
            gCurrActStarNum = 0;
            gCurrActNum = 0;
        }
    }

    if (gNetworkPlayerLocal == NULL) { return; }

    player_changed_level(gNetworkPlayerLocal, gCurrCourseNum, gCurrActStarNum, gCurrLevelNum, gCurrAreaIndex);
    LOG_INFO("tx change level (local)");
}
