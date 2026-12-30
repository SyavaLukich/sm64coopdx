#ifndef MODERATOR_LIST_H
#define MODERATOR_LIST_H

#include <stdbool.h>

extern char** gModeratorAddresses;
extern bool* gModerator;
extern u16 gModeratorCount;

void moderator_list_clear(void);
// P2P phase 5: entries are Discord IDs (see ban_list.h).
void moderator_list_add(char* discordId, bool perm);
bool moderator_list_contains(char* discordId);

#endif