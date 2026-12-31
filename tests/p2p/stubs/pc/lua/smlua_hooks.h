#pragma once
/* Минимальная замена src/pc/lua/smlua_hooks.h: настоящий тянет
 * smlua.h (весь Lua-стек). network_player.c нужны только два
 * события; макрос диспетча — как в настоящем заголовке. */
#include <stdbool.h>

struct MarioState;

enum HookType {
    HOOK_ON_PLAYER_CONNECTED,
    HOOK_ON_PLAYER_DISCONNECTED,
};

#define smlua_call_event_hooks(hookEventType, ...) \
    smlua_call_event_hooks_##hookEventType(__VA_ARGS__)

bool smlua_call_event_hooks_HOOK_ON_PLAYER_CONNECTED(struct MarioState* marioState);
bool smlua_call_event_hooks_HOOK_ON_PLAYER_DISCONNECTED(struct MarioState* marioState);
