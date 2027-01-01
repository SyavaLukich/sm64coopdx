#ifndef P2P_TEST_CONFIGFILE_H
#define P2P_TEST_CONFIGFILE_H
/* Замена src/pc/configfile.h: только то, что нужно network_player.h
 * и network_utils.c. Формы PlayerPalette/PlayerPart — как в настоящих
 * src/pc/configfile.h + src/game/player_palette.h. */
#include <stdbool.h>
#include <PR/ultratypes.h>

#define MAX_CONFIG_STRING 64
#define DEFAULT_PORT 7777

/* Поля, нужные p2p-транспорту (фаза 2); в игре — настоящие extern'ы. */
extern unsigned int configP2pPort;
extern char         configP2pPublicIp[MAX_CONFIG_STRING];
extern char         configP2pRelay[MAX_CONFIG_STRING];
extern char         configP2pRoom[MAX_CONFIG_STRING];
extern unsigned int configP2pUpnp;
extern char         configLastInvite[MAX_CONFIG_STRING];
extern char         configJoinIp[MAX_CONFIG_STRING];
extern unsigned int configJoinPort;

typedef u8 Color[3];

enum PlayerPart {
    PANTS, SHIRT, GLOVES, SHOES, HAIR, SKIN, CAP, EMBLEM, PLAYER_PART_MAX, METAL = CAP
};

struct PlayerPalette {
    Color parts[PLAYER_PART_MAX];
};

/* network_player.c (network_player_init) — как в настоящем src/pc/configfile.h */
extern char         configPlayerName[MAX_CONFIG_STRING];
extern unsigned int configPlayerModel;
extern struct PlayerPalette configPlayerPalette;

#endif
