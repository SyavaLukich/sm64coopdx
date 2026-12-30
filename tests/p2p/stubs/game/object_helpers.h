#ifndef P2P_TEST_OBJECT_HELPERS_H
#define P2P_TEST_OBJECT_HELPERS_H
/* Замена src/game/object_helpers.h: нужно sync_object_should_own. */
#include <stdbool.h>

struct MarioState;

bool is_player_in_local_area(struct MarioState* marioState);

#endif
