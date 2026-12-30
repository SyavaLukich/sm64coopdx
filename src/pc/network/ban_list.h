#ifndef BAN_LIST_H
#define BAN_LIST_H

#include <stdbool.h>

extern char** gBanAddresses;
extern bool* gBanPerm;
extern u16 gBanCount;

// P2P phase 5: entries are Discord IDs (nb. legacy config entries written
// when this list was IP-based are inert: they never match a Discord ID).
void ban_list_add(char* discordId, bool perm);
bool ban_list_contains(char* discordId);

#endif