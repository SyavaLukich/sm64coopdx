#ifndef P2P_TEST_OBJECT_HELPERS_H
#define P2P_TEST_OBJECT_HELPERS_H
/* Замена src/game/object_helpers.h: нужно sync_object_should_own. */
#include <stdbool.h>
#include <PR/ultratypes.h>

struct MarioState;
struct Object;

bool is_player_in_local_area(struct MarioState* marioState);
void obj_set_model(struct Object* obj, s32 modelID);

#endif
