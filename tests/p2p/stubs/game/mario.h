#ifndef P2P_TEST_MARIO_H
#define P2P_TEST_MARIO_H
/* Минимальная замена src/game/mario.h для network_player.c:
 * только то, что дёргает update_model/disconnected. */
#include "types.h"

struct MarioState;
struct Character;

enum CharacterType {
    CT_MARIO = 0,
    CT_LUIGI,
    CT_TOAD,
    CT_WALUIGI,
    CT_WARIO,
    CT_MAX,
};

extern struct Character gCharacters[];
extern BehaviorScript* bhvMario;

void init_mario_single_from_save_file(struct MarioState* m, u16 index);

#endif
