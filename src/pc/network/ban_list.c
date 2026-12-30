#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <PR/ultratypes.h>
#include "ban_list.h"
#include "pc/debuglog.h"

char** gBanAddresses = NULL;
bool* gBanPerm = NULL;
u16 gBanCount = 0;

void ban_list_add(char* discordId, bool perm) {
    u16 index = gBanCount++;
    if (gBanAddresses == NULL) {
        gBanAddresses = malloc(sizeof(char*) * gBanCount);
        gBanPerm = malloc(sizeof(bool) * gBanCount);
    } else {
        gBanAddresses = realloc(gBanAddresses, sizeof(char*) * gBanCount);
        assert(gBanAddresses != NULL);
        gBanPerm = realloc(gBanPerm, sizeof(bool) * gBanCount);
        assert(gBanPerm != NULL);
    }
    if (gBanAddresses == NULL) {
        LOG_ERROR("Failed to allocate gBanAddresses");
        return;
    }
    if (gBanPerm == NULL) {
        LOG_ERROR("Failed to allocate gBanPerm");
        return;
    }
    gBanAddresses[index] = strdup(discordId);
    gBanPerm[index] = perm;
}

bool ban_list_contains(char* discordId) {
    if (gBanAddresses == NULL || discordId == NULL) {
        return false;
    }
    // Players without a Discord identity ("", or the "0" placeholder from
    // get_local_discord_id()) cannot be matched by key: never ban them
    // wholesale via a stray "0" entry.
    if (discordId[0] == '\0' || strcmp(discordId, "0") == 0) {
        return false;
    }

    for (s32 i = 0; i < gBanCount; i++) {
        if (gBanAddresses[i] == NULL) { continue; }
        if (strcmp(discordId, gBanAddresses[i]) == 0) {
            return true;
        }
    }

    return false;
}
