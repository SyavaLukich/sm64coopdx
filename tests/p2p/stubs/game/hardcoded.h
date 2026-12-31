#ifndef P2P_TEST_HARDCODED_H
#define P2P_TEST_HARDCODED_H
/* Минимальная замена src/game/hardcoded.h: настоящий тянет
 * behavior_table.h и настоящий types.h. network_player.c нужен
 * только gLevelValues.entryLevel. */
#include "types.h"
#include <PR/ultratypes.h>

enum LevelNum {
    LEVEL_NONE = 0,
    LEVEL_FIRST = 1,
    LEVEL_LAST = 88,
};

struct LevelValues {
    u8 fixCollisionBugs;
    u8 fixCollisionBugsRoundedCorners;
    u8 fixCollisionBugsFalseLedgeGrab;
    u8 fixCollisionBugsGroundPoundBonks;
    u8 fixCollisionBugsPickBestWall;
    u8 fixVanishFloors;
    u8 fixInvalidShellRides;
    u8 hudCapTimer;
    u8 hudRedCoinsRadar;
    u8 hudSecretsRadar;
    u8 starHeal;
    u8 mushroom1UpHeal;
    u8 floatingStarDance;
    u8 previewBlueCoins;
    u8 respawnBlueCoinsSwitch;
    u8 visibleSecrets;
    u8 showStarNumber;
    u8 extendedPauseDisplay;
    u8 pauseExitAnywhere;
    u8 disableActs;
    u8 bubbleOnDeathBarrierInCapStages;
    enum LevelNum entryLevel;
    enum LevelNum exitCastleLevel;
    s16 exitCastleArea;
    u8 exitCastleWarpNode;
    s16 wingCapLookUpReq;
    enum LevelNum skipCreditsAt;
    u16 pssSlideStarTime;
    u8 pssSlideStarIndex;
    s16 coinsRequiredForCoinStar;
};

extern struct LevelValues gLevelValues;

#endif
