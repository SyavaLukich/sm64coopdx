#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <PR/ultratypes.h>
#include "moderator_list.h"
#include "pc/debuglog.h"

char** gModeratorAddresses = NULL;
bool* gModerator = NULL;
u16 gModeratorCount = 0;

void moderator_list_clear(void) {
    for (u16 i = 0; i < gModeratorCount; i++) {
        if (gModeratorAddresses[i] == NULL) { continue; }
        free(gModeratorAddresses[i]);
    }
    gModeratorCount = 0;

    if (gModeratorAddresses != NULL) {
        free(gModeratorAddresses);
        gModeratorAddresses = NULL;
    }
    if (gModerator != NULL) {
        free(gModerator);
        gModerator = NULL;
    }
}

void moderator_list_add(char* discordId, bool perm) {
    u16 index = gModeratorCount++;
    if (gModeratorAddresses == NULL) {
        gModeratorAddresses = malloc(sizeof(char*) * gModeratorCount);
        gModerator = malloc(sizeof(bool) * gModeratorCount);
    } else {
        gModeratorAddresses = realloc(gModeratorAddresses, sizeof(char*) * gModeratorCount);
        assert(gModeratorAddresses != NULL);
        gModerator = realloc(gModerator, sizeof(bool) * gModeratorCount);
        assert(gModerator != NULL);
    }
    if (gModeratorAddresses == NULL) {
        LOG_ERROR("Failed to allocate gModeratorAddresses");
        return;
    }
    if (gModerator == NULL) {
        LOG_ERROR("Failed to allocate gModerator");
        return;
    }
    gModeratorAddresses[index] = strdup(discordId);
    gModerator[index] = perm;
}

bool moderator_list_contains(char* discordId) {
    if (gModeratorAddresses == NULL || discordId == NULL) {
        return false;
    }
    // No Discord identity ("", "0") can never be a listed moderator.
    if (discordId[0] == '\0' || strcmp(discordId, "0") == 0) {
        return false;
    }

    for (s32 i = 0; i < gModeratorCount; i++) {
        if (gModeratorAddresses[i] == NULL) { continue; }
        if (strcmp(discordId, gModeratorAddresses[i]) == 0) {
            return true;
        }
    }

    return false;
}
