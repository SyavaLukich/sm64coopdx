#include <stdio.h>
#include <zlib.h>
#include "../network.h"
#include "pc/network/ban_list.h"
#include "pc/debuglog.h"

static u32 sCompBufferLen = 0;
static Bytef* sCompBuffer = NULL;

static void increase_comp_buffer(u32 compressedLen) {
    if (compressedLen <= sCompBufferLen && sCompBuffer) { return; }

    if (sCompBuffer != NULL) { free(sCompBuffer); }

    sCompBufferLen = compressedLen;
    sCompBuffer = (Bytef*)malloc(sCompBufferLen);
}

void packet_compress(struct Packet* p, u8** compBuffer, u32* compSize) {
    uLong sourceSize = p->dataLength + sizeof(u32);
    uLongf compressedLen = compressBound(sourceSize);
    increase_comp_buffer(PACKET_LENGTH);

    if (sCompBuffer && compress2((Bytef*)sCompBuffer, &compressedLen, (Bytef*)p->buffer, sourceSize, Z_BEST_COMPRESSION) == Z_OK) {
        *compBuffer = sCompBuffer;
        *compSize = compressedLen;
    } else {
        *compBuffer = NULL;
        *compSize = 0;
    }
}

bool packet_decompress(struct Packet* p, u8* compBuffer, u32 compSize) {
    increase_comp_buffer(PACKET_LENGTH);
    if (!sCompBuffer) { return false; }
    uLong decompSize = PACKET_LENGTH;
    if (uncompress((Bytef*)p->buffer, &decompSize, (Bytef*)compBuffer, compSize) == Z_OK) {
        p->dataLength = decompSize - sizeof(u32);
        return true;
    } else {
        return false;
    }
}

void packet_process(struct Packet* p) {
    if (gNetworkType == NT_NONE) { return; }
    if (p->levelAreaMustMatch) {
        extern s16 gCurrCourseNum, gCurrActStarNum, gCurrLevelNum, gCurrAreaIndex;
        bool levelAreaMismatch =
            (p->courseNum    != gCurrCourseNum
             || p->actNum    != gCurrActStarNum
             || p->levelNum  != gCurrLevelNum
             || p->areaIndex != gCurrAreaIndex);
        // drop packet
        if (levelAreaMismatch) {
            if (gNetworkType != NT_SERVER) {
                LOG_INFO("dropping level mismatch packet %d", p->packetType);
                LOG_INFO("    (%d, %d, %d, %d) != (%d, %d, %d, %d)", p->courseNum, p->actNum, p->levelNum, p->areaIndex, gCurrCourseNum, gCurrActStarNum, gCurrLevelNum, gCurrAreaIndex);
            }
            return;
        }
    } else if (p->levelMustMatch) {
        extern s16 gCurrCourseNum, gCurrActStarNum, gCurrLevelNum;
        bool levelMismatch =
            (p->courseNum != gCurrCourseNum
                || p->actNum != gCurrActStarNum
                || p->levelNum != gCurrLevelNum);
        // drop packet
        if (levelMismatch) {
            if (gNetworkType != NT_SERVER) {
                LOG_INFO("dropping level mismatch packet %d", p->packetType);
                LOG_INFO("    (%d, %d, %d) != (%d, %d, %d)", p->courseNum, p->actNum, p->levelNum, gCurrCourseNum, gCurrActStarNum, gCurrLevelNum);
            }
            return;
        }
    }

    switch (p->packetType) {
        case PACKET_ACK:                     network_receive_ack(p);                     break;
        case PACKET_PLAYER:                  network_receive_player(p);                  break;
        case PACKET_OBJECT:                  network_receive_object(p);                  break;
        case PACKET_SPAWN_OBJECTS:           network_receive_spawn_objects(p);           break;
        case PACKET_SPAWN_STAR:              network_receive_spawn_star(p);              break;
        case PACKET_SPAWN_STAR_NLE:          network_receive_spawn_star_nle(p);          break;
        case PACKET_COLLECT_STAR:            network_receive_collect_star(p);            break;
        case PACKET_COLLECT_COIN:            network_receive_collect_coin(p);            break;
        case PACKET_COLLECT_ITEM:            network_receive_collect_item(p);            break;
        case PACKET_GLOBAL_POPUP:            network_receive_global_popup(p);            break;
        case PACKET_DEBUG_SYNC:              network_receive_debug_sync(p);              break;
        case PACKET_JOIN_REQUEST:            network_receive_join_request(p);            break;
        case PACKET_JOIN:                    network_receive_join(p);                    break;
        case PACKET_CHAT:                    network_receive_chat(p);                    break;
        case PACKET_KICK:                    network_receive_kick(p);                    break;
        case PACKET_COMMAND:                 network_receive_chat_command(p);            break;
        case PACKET_MODERATOR:               network_receive_moderator(p);               break;
        case PACKET_KEEP_ALIVE:              network_receive_keep_alive(p);              break;
        case PACKET_P2P_PUNCH:               network_receive_punch(p);                   break;
        case PACKET_P2P_PUNCH_ACK:           network_receive_punch_ack(p);               break;
        case PACKET_PEER_ENDPOINTS:          network_receive_peer_endpoints(p);          break;
        case PACKET_PEER_JOINED:             network_receive_peer_joined(p);             break;
        case PACKET_PEER_LEFT:               network_receive_peer_left(p);               break;
        case PACKET_LEAVING:                 network_receive_leaving(p);                 break;
        case PACKET_SAVE_FILE:               network_receive_save_file(p);               break;
        case PACKET_SAVE_SET_FLAG:           network_receive_save_set_flag(p);           break;
        case PACKET_SAVE_REMOVE_FLAG:        network_receive_save_remove_flag(p);        break;
        case PACKET_NETWORK_PLAYERS:         network_receive_network_players(p);         break;
        case PACKET_DEATH:                   network_receive_death(p);                   break;

        case PACKET_PING:                    network_receive_ping(p);                    break;
        case PACKET_PONG:                    network_receive_pong(p);                    break;

        // location (P2P phase 4: change level/area is local-only now,
        // the mediation packets PACKET_CHANGE_LEVEL/AREA are gone)
        case PACKET_LEVEL_AREA_REQUEST:      network_receive_level_area_request(p);      break;
        case PACKET_LEVEL_REQUEST:           network_receive_level_request(p);           break;
        case PACKET_LEVEL:                   network_receive_level(p);                   break;
        case PACKET_AREA_REQUEST:            network_receive_area_request(p);            break;
        case PACKET_AREA:                    network_receive_area(p);                    break;
        case PACKET_SYNC_VALID:              network_receive_sync_valid(p);              break;
        case PACKET_LEVEL_SPAWN_INFO:        network_receive_level_spawn_info(p);        break;
        case PACKET_LEVEL_MACRO:             network_receive_level_macro(p);             break;
        case PACKET_LEVEL_AREA_INFORM:       network_receive_level_area_inform(p);       break;
        case PACKET_LEVEL_RESPAWN_INFO:      network_receive_level_respawn_info(p);      break;
        case PACKET_CHANGE_WATER_LEVEL:      network_receive_change_water_level(p);      break;

        case PACKET_PLAYER_SETTINGS:         network_receive_player_settings(p);         break;

        case PACKET_MOD_LIST_REQUEST:        network_receive_mod_list_request(p);        break;
        case PACKET_MOD_LIST:                network_receive_mod_list(p);                break;
        case PACKET_DOWNLOAD_REQUEST:        network_receive_download_request(p);        break;
        case PACKET_DOWNLOAD:                network_receive_download(p);                break;
        case PACKET_MOD_LIST_ENTRY:          network_receive_mod_list_entry(p);          break;
        case PACKET_MOD_LIST_FILE:           network_receive_mod_list_file(p);           break;
        case PACKET_MOD_LIST_DONE:           network_receive_mod_list_done(p);           break;

        case PACKET_LUA_SYNC_TABLE_REQUEST:  network_receive_lua_sync_table_request(p);  break;
        case PACKET_LUA_SYNC_TABLE:          network_receive_lua_sync_table(p);          break;

        case PACKET_NETWORK_PLAYERS_REQUEST: network_receive_network_players_request(p); break;

        case PACKET_REQUEST_FAILED:          network_receive_request_failed(p);          break;

        case PACKET_LUA_CUSTOM:              network_receive_lua_custom(p);              break;
        case PACKET_LUA_CUSTOM_BYTESTRING:   network_receive_lua_custom_bytestring(p);   break;

        // custom
        case PACKET_CUSTOM:                  network_receive_custom(p);                  break;
        default: LOG_ERROR("received unknown packet: %d", p->buffer[0]);
    }
}

void packet_receive(struct Packet* p) {
    u8 packetType = (u8)p->buffer[0];

    // send an ACK if requested
    network_send_ack(p);

    // refuse packets from banned players
    if (gNetworkType == NT_SERVER) {
        if (ban_list_contains(gNetworkSystem->get_id_str(p->localIndex))) {
            LOG_INFO("kicking banned player");
            network_send_kick(p->localIndex, EKT_BANNED);
            return;
        }
    }

    // refuse packets from unknown players other than join request
    if (gNetworkType == NT_SERVER && p->localIndex == UNKNOWN_LOCAL_INDEX && !network_allow_unknown_local_index(packetType)) {
        if (gNetworkStartupTimer > 0) {
            LOG_INFO("refusing packet from unknown player on startup, packetType: %d", packetType);
            return;
        }
        if (packetType != PACKET_PLAYER) {
            LOG_INFO("closing connection for packetType: %d", packetType);
            network_send_kick(0, EKT_CLOSE_CONNECTION);
        }
        LOG_INFO("refusing packet from unknown player, packetType: %d", packetType);
        return;
    }

    // P2P phase 3: endpoint validation. A packet must come from the endpoint
    // bound to its localIndex slot in the transport peer table; senders the
    // transport cannot identify are only allowed for handshake packet types
    // (the NT_SERVER unknown handling above already refused the rest there,
    // and PACKET_JOIN is allowlisted for the pre-join window on clients).
    if (p->localIndex == UNKNOWN_LOCAL_INDEX) {
        if (!network_allow_unknown_local_index(packetType)) {
            LOG_INFO("refusing packet type %d from unknown peer", packetType);
            return;
        }
    } else if (p->localIndex < MAX_PLAYERS && p->addr != NULL) {
        void* expectedAddr = gNetworkSystem->dup_addr(p->localIndex);
        if (expectedAddr != NULL) {
            bool addrMatches = gNetworkSystem->match_addr(expectedAddr, p->addr);
            free(expectedAddr);
            if (!addrMatches) {
                LOG_INFO("refusing packet type %d from mismatched endpoint", packetType);
                return;
            }
        }
    }

    // check if we've already seen this packet
    if (p->localIndex != 0 && p->localIndex != UNKNOWN_LOCAL_INDEX && p->seqId != 0 && gNetworkPlayers[p->localIndex].connected) {
        u32 packetHash = packet_hash(p);
        struct NetworkPlayer* np = &gNetworkPlayers[p->localIndex];
        for (s32 i = 0; i < MAX_RX_SEQ_IDS; i++) {
            if (np->rxSeqIds[i] == p->seqId && np->rxPacketHash[i] == packetHash) {
                LOG_INFO("received duplicate packet %u", packetType);
                return;
            }
        }
        // remember seq id
        np->rxSeqIds[np->onRxSeqId] = p->seqId;
        np->rxPacketHash[np->onRxSeqId] = packetHash;
        np->onRxSeqId++;
        //if (np->onRxSeqId >= MAX_RX_SEQ_IDS) { np->onRxSeqId = 0; }
    }

    // parse the packet without processing the rest
    if (packet_initial_read(p)) {
        // P2P phase 1: no server forwarding — senders address packets directly
        // to their peer (destGlobalId remains only a validation hint).
        if (p->orderedGroupId != 0) {
            // add the packet to the ordered bucket (may process immediately if it's in order)
            packet_ordered_add(p);
        } else {
            // process the packet
            packet_process(p);
        }
    } else {
        LOG_ERROR("packet initial read failed, packetType: %d", packetType);
    }

    // P2P phase 1: no server broadcast relay — senders broadcast peer-by-peer
    // via network_send(). requestBroadcast remains only as a wire flag hint.
}

bool packet_spoofed(struct Packet* p, u8 globalIndex) {
    // P2P phase 3: always verify (the old requireServerBroadcast exemption
    // for relay-style transports is gone; unknown senders were already
    // refused above for non-handshake packet types).
    if (p->localIndex == UNKNOWN_LOCAL_INDEX) { return false; }
    if (p->localIndex >= MAX_PLAYERS) { return true; }

    return (gNetworkPlayers[p->localIndex].globalIndex != globalIndex);
}
