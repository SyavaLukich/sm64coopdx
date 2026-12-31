#include <stdio.h>
#include "../network.h"
#include "../p2p/p2p.h" // sessionToken for NS_P2P (phase 4)
#include "object_fields.h"
#include "object_constants.h"
#include "behavior_table.h"
#include "course_table.h"
#include "game/interaction.h"
#include "engine/math_util.h"
#include "game/save_file.h"
#include "game/level_update.h"
#include "game/hardcoded.h"
#include "pc/fs/fs.h"
#include "PR/os_eeprom.h"
#include "pc/network/version.h"
#include "pc/network/ban_list.h" // P2P phase 5: ban by Discord ID at join
#include "pc/djui/djui.h"
#include "pc/djui/djui_panel.h"
#include "pc/djui/djui_panel_modlist.h"
#include "pc/djui/djui_panel_playerlist.h"
#include "pc/djui/djui_panel_menu.h"
#include "pc/djui/djui_panel_join_message.h"
#include "pc/utils/string_builder.h"
//#define DISABLE_MODULE_LOG 1
#include "pc/debuglog.h"
#include "pc/utils/misc.h"
#include "pc/mods/mods.h"
#include "pc/lua/smlua.h"
#include "pc/configfile.h"
#include "pc/lua/utils/smlua_misc_utils.h"

extern u8* gOverrideEeprom;
static u8 eeprom[512] = { 0 };

static u8   sJoinRequestPlayerModel;
static struct PlayerPalette sJoinRequestPlayerPalette;
static char sJoinRequestPlayerName[MAX_CONFIG_STRING];
static char sJoinRequestDiscordId[64];
bool gCurrentlyJoining = false;

void network_send_join_request(void) {
    SOFT_ASSERT(gNetworkType == NT_PEER);

    gNetworkSentJoin = true;
    gOverrideEeprom = eeprom;

    struct Packet p = { 0 };
    packet_init(&p, PACKET_JOIN_REQUEST, true, PLMT_NONE);
    char version[MAX_VERSION_LENGTH] = { 0 };
    snprintf(version, MAX_VERSION_LENGTH, "%s", get_version());
    packet_write(&p, &version, sizeof(u8) * MAX_VERSION_LENGTH);

    packet_write(&p, &configPlayerModel,   sizeof(u8));
    packet_write(&p, &configPlayerPalette, sizeof(struct PlayerPalette));
    packet_write(&p, &configPlayerName,    sizeof(u8) * MAX_CONFIG_STRING);

    // P2P phase 5: Discord ID for host ban/moderator lists (zero-padded;
    // copy first — get_local_discord_id() may return a short literal)
    char discordId[64] = { 0 };
    snprintf(discordId, sizeof(discordId), "%s", get_local_discord_id());
    packet_write(&p, &discordId, sizeof(u8) * 64);

    network_send_to(network_host_local_index(), &p);
    LOG_INFO("sending join request");
}

void network_receive_join_request(struct Packet* p) {
    SOFT_ASSERT(gNetworkType == NT_HOST);
    LOG_INFO("received join request");

    if (p->dataLength > 5) {
        char version[MAX_VERSION_LENGTH] = { 0 };
        packet_read(p, &version, sizeof(u8) * MAX_VERSION_LENGTH);
        packet_read(p, &sJoinRequestPlayerModel,   sizeof(u8));
        packet_read(p, &sJoinRequestPlayerPalette, sizeof(struct PlayerPalette));
        packet_read(p, &sJoinRequestPlayerName,    sizeof(u8) * MAX_CONFIG_STRING);
        // P2P phase 5: Discord ID (absent in pre-phase-5 clients: buffer is
        // zero-initialized, reads as "" and ban matching skips it)
        packet_read(p, &sJoinRequestDiscordId, sizeof(u8) * 64);
    } else {
        sJoinRequestPlayerModel = 0;
        sJoinRequestPlayerPalette = DEFAULT_MARIO_PALETTE;
        snprintf(sJoinRequestPlayerName, MAX_CONFIG_STRING, "%s", "Player");
        sJoinRequestDiscordId[0] = '\0';
    }

    // P2P phase 5: enforce the ban list here, keyed by Discord ID.
    // (Endpoint-matched bans were meaningless behind NAT.)
    if (ban_list_contains(sJoinRequestDiscordId)) {
        LOG_INFO("refusing banned player, discord id: %s", sJoinRequestDiscordId);
        network_send_kick((p->localIndex < MAX_PLAYERS) ? p->localIndex : 0, EKT_BANNED);
        return;
    }

    network_send_join(p);
}

void network_send_join(struct Packet* joinRequestPacket) {
    SOFT_ASSERT(gNetworkType == NT_HOST);

    // figure out id
    u8 globalIndex = joinRequestPacket->localIndex;
    if (globalIndex != UNKNOWN_LOCAL_INDEX) {
        // The transport already picked a slot for the joiner. At the
        // founding host slots are identities; at a promoted host
        // (phase 8) they are not — invert the slot mapping.
        globalIndex = network_global_index_from_local(globalIndex);
    }
    u8 connectedCount = 0;
    for (u32 i = 0; i < MAX_PLAYERS; i++) {
        if (gNetworkPlayers[i].connected) { connectedCount++; }
    }
    if (globalIndex == UNKNOWN_LOCAL_INDEX) {
        // Smallest unused global (0 stays reserved for the founder);
        // scanning free slots here would hand a promoted host a
        // global that is already taken (possibly its own).
        for (u32 g = 1; g < MAX_PLAYERS; g++) {
            bool used = false;
            for (u32 i = 0; i < MAX_PLAYERS; i++) {
                if (gNetworkPlayers[i].connected && gNetworkPlayers[i].globalIndex == g) { used = true; break; }
            }
            if (!used) { globalIndex = (u8)g; break; }
        }
    }
    if (globalIndex == UNKNOWN_LOCAL_INDEX || connectedCount >= gServerSettings.maxPlayers) {
        network_send_kick(0, EKT_FULL_PARTY);
        return;
    }
    LOG_INFO("chose globalIndex: %d", globalIndex);

    // do connection event
    u8 hostLocalIndex = network_player_connected(NPT_PEER, globalIndex, sJoinRequestPlayerModel, &sJoinRequestPlayerPalette, sJoinRequestPlayerName, sJoinRequestDiscordId);

    fs_file_t* fp = fs_open(SAVE_FILENAME);
    if (fp != NULL) {
        fs_read(fp, eeprom, 512);
        fs_close(fp);
    }

    char version[MAX_VERSION_LENGTH] = { 0 };
    snprintf(version, MAX_VERSION_LENGTH, "%s", get_version());
    LOG_INFO("sending version: %s", version);

    struct Packet p = { 0 };
    packet_init(&p, PACKET_JOIN, true, PLMT_NONE);
    packet_write(&p, &version, sizeof(u8) * MAX_VERSION_LENGTH);
    packet_write(&p, &globalIndex, sizeof(u8));
    packet_write(&p, &gCurrSaveFileNum, sizeof(s16));
    packet_write(&p, &gServerSettings.playerInteractions, sizeof(u8));
    packet_write(&p, &gServerSettings.bouncyLevelBounds, sizeof(u8));
    packet_write(&p, &gServerSettings.playerKnockbackStrength, sizeof(u8));
    packet_write(&p, &gServerSettings.stayInLevelAfterStar, sizeof(u8));
    packet_write(&p, &gServerSettings.skipIntro, sizeof(u8));
    packet_write(&p, &gServerSettings.bubbleDeath, sizeof(u8));
    packet_write(&p, &gServerSettings.headlessServer, sizeof(u8));
    packet_write(&p, &gServerSettings.nametags, sizeof(u8));
    packet_write(&p, &gServerSettings.maxPlayers, sizeof(u8));
    packet_write(&p, &gServerSettings.pauseAnywhere, sizeof(u8));
    packet_write(&p, &gServerSettings.pvpType, sizeof(u8));
    packet_write(&p, eeprom, sizeof(u8) * 512);

    // P2P phase 4: session token (host-generated; legacy transports write 0)
    u64 sessionToken = (gNetworkSystem == &gNetworkSystemP2p) ? p2p_session_token() : 0;
    packet_write(&p, &sessionToken, sizeof(u64));

    // P2P phase 8: tell the joiner who the host is (not necessarily
    // global 0 after a host migration)
    u8 hostGlobalIndex = gNetworkPlayerLocal->globalIndex;
    packet_write(&p, &hostGlobalIndex, sizeof(u8));

    network_send_to(hostLocalIndex, &p);
    LOG_INFO("sending join packet");

    // P2P phase 4: tell existing peers about the newcomer (+endpoint),
    // and give the joiner everyone's endpoints for direct punching
    network_send_peer_joined(&gNetworkPlayers[hostLocalIndex]);
    network_send_peer_endpoints(hostLocalIndex);

    network_send_network_players(hostLocalIndex);
}

void network_receive_join(struct Packet* p) {
    SOFT_ASSERT(gNetworkType == NT_PEER);
    if (gNetworkPlayerLocal != NULL) { return; }
    LOG_INFO("received join packet");
    gCurrentlyJoining = true;

    gOverrideEeprom = eeprom;

    char version[MAX_VERSION_LENGTH] = { 0 };
    snprintf(version, MAX_VERSION_LENGTH, "%s", get_version());
    LOG_INFO("client has version: %s", version);

    char remoteVersion[MAX_VERSION_LENGTH] = { 0 };
    u8 myGlobalIndex = UNKNOWN_GLOBAL_INDEX;

    if (gNetworkPlayerLocal != NULL && gNetworkPlayerLocal->connected) {
        LOG_ERROR("Received join packet, but already in-game!");
        return;
    }

    // verify version
    packet_read(p, &remoteVersion, sizeof(u8) * MAX_VERSION_LENGTH);
    LOG_INFO("server has version: %s", version);
    if (memcmp(version, remoteVersion, MAX_VERSION_LENGTH) != 0) {
        network_shutdown(true, false, false, false);
        LOG_ERROR("version mismatch");
        char mismatchMessage[256] = { 0 };
        snprintf(mismatchMessage, 256, "\\#ffa0a0\\Error:\\#dcdcdc\\ Version mismatch.\n\nYour version: \\#a0a0ff\\%s\\#dcdcdc\\\nTheir version: \\#a0a0ff\\%s\\#dcdcdc\\\n\nSomeone is out of date!\n", version, remoteVersion);
        djui_panel_join_message_error(mismatchMessage);
        return;
    }

    packet_read(p, &myGlobalIndex, sizeof(u8));
    packet_read(p, &gCurrSaveFileNum, sizeof(s16));
    packet_read(p, &gServerSettings.playerInteractions, sizeof(u8));
    packet_read(p, &gServerSettings.bouncyLevelBounds, sizeof(u8));
    packet_read(p, &gServerSettings.playerKnockbackStrength, sizeof(u8));
    packet_read(p, &gServerSettings.stayInLevelAfterStar, sizeof(u8));
    packet_read(p, &gServerSettings.skipIntro, sizeof(u8));
    packet_read(p, &gServerSettings.bubbleDeath, sizeof(u8));
    packet_read(p, &gServerSettings.headlessServer, sizeof(u8));
    packet_read(p, &gServerSettings.nametags, sizeof(u8));
    packet_read(p, &gServerSettings.maxPlayers, sizeof(u8));
    packet_read(p, &gServerSettings.pauseAnywhere, sizeof(u8));
    packet_read(p, &gServerSettings.pvpType, sizeof(u8));
    packet_read(p, eeprom, sizeof(u8) * 512);

    // P2P phase 4: learn the session token (punching peers needs it;
    // PUNCH_ACK may have taught us already — setter keeps the first)
    u64 sessionToken = 0;
    packet_read(p, &sessionToken, sizeof(u64));
    if (gNetworkSystem == &gNetworkSystemP2p) {
        p2p_set_session_token(sessionToken);
    }

    // P2P phase 8: the host need not be global 0 — read who it is and
    // create the local player first so the host entry lands at its
    // mapped slot (network_player_connected consults the mapping)
    u8 hostGlobalIndex = 0;
    packet_read(p, &hostGlobalIndex, sizeof(u8));
    network_player_connected(NPT_LOCAL, myGlobalIndex, configPlayerModel, &configPlayerPalette, configPlayerName, get_local_discord_id());
    network_player_connected(NPT_HOST, hostGlobalIndex, 0, &DEFAULT_MARIO_PALETTE, "Player", "0");
    djui_chat_box_create();

    save_file_load_all(TRUE);

    djui_panel_shutdown();
    update_all_mario_stars();

    fake_lvl_init_from_save_file();

    mods_activate(&gRemoteMods);
    djui_panel_modlist_create(NULL);
    smlua_init();
    dynos_behavior_hook_all_custom_behaviors();

    network_send_network_players_request();
    network_send_lua_sync_table_request();

    gCurrentlyJoining = false;
    smlua_call_event_hooks(HOOK_JOINED_GAME);
    extern s16 gChangeLevel;
    gChangeLevel = gLevelValues.entryLevel;

    gAllowOrderedPacketClear = 1;
}
