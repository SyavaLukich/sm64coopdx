#include <stdio.h>
#include <string.h>
#include "../network.h"
#include "pc/debuglog.h"

/* P2P phase 4: host-distributed peer signaling.
 * The host is the rendezvous: on every join it (a) broadcasts
 * PEER_JOINED about the new player to all existing peers, and
 * (b) sends the joiner a PEER_ENDPOINTS packet with every connected
 * peer's endpoint. Receivers bind endpoints through the transport
 * (set_endpoint_str) and the transport's update loop punches them.
 * PEER_LEFT is the host's kick/departure notification to everyone. */

#define PEER_ENDPOINT_STR_MAX 200

static void packet_write_endpoint(struct Packet* p, u8 localIndex) {
    const char* str = (gNetworkSystem->get_endpoint_str != NULL)
        ? gNetworkSystem->get_endpoint_str(localIndex) : NULL;
    u8 len = (str != NULL) ? (u8)strlen(str) : 0;
    if (len > PEER_ENDPOINT_STR_MAX) { len = PEER_ENDPOINT_STR_MAX; }
    packet_write(p, &len, sizeof(u8));
    if (len > 0) { packet_write(p, (void*)str, len); }
}

static u8 packet_read_endpoint(struct Packet* p, char* buf, u16 bufSize) {
    u8 len = 0;
    packet_read(p, &len, sizeof(u8));
    if (len == 0 || bufSize == 0) {
        if (bufSize > 0) { buf[0] = '\0'; }
        return 0;
    }
    u8 toCopy = (len < bufSize) ? len : (u8)(bufSize - 1);
    packet_read(p, buf, toCopy);
    for (u8 i = toCopy; i < len; i++) {
        u8 dummy;
        packet_read(p, &dummy, sizeof(u8));
    }
    buf[toCopy] = '\0';
    return toCopy;
}

static bool peer_sender_is_host(struct Packet* p) {
    /* P2P phase 8: the host is whoever was elected, not necessarily
     * globalIndex 0 anymore. */
    return (p->localIndex != UNKNOWN_LOCAL_INDEX
        && network_global_index_from_local(p->localIndex) == network_host_global_index());
}

static void peer_set_endpoint(u8 localIndex, char* endpointStr) {
    if (localIndex == UNKNOWN_LOCAL_INDEX || localIndex == 0) { return; }
    if (endpointStr == NULL || endpointStr[0] == '\0') { return; }
    if (gNetworkSystem->set_endpoint_str != NULL) {
        gNetworkSystem->set_endpoint_str(localIndex, endpointStr);
    }
}

/* --- PEER_ENDPOINTS: хост -> джойнер, endpoint'ы всех подключённых --- */

void network_send_peer_endpoints(u8 toLocalIndex) {
    SOFT_ASSERT(gNetworkType == NT_HOST);

    u8 connectedCount = network_player_connected_count();

    struct Packet p = { 0 };
    packet_init(&p, PACKET_PEER_ENDPOINTS, true, PLMT_NONE);
    packet_write(&p, &connectedCount, sizeof(u8));
    for (s32 i = 0; i < MAX_PLAYERS; i++) {
        if (!gNetworkPlayers[i].connected) { continue; }
        packet_write(&p, &gNetworkPlayers[i].globalIndex, sizeof(u8));
        packet_write_endpoint(&p, (u8)i);
    }

    network_send_to(toLocalIndex, &p);
    LOG_INFO("sent %d peer endpoints to %d", connectedCount, toLocalIndex);
}

void network_receive_peer_endpoints(struct Packet* p) {
    if (gNetworkType != NT_PEER) {
        LOG_ERROR("peer endpoints received as non-client... refuse!");
        return;
    }
    if (!peer_sender_is_host(p)) {
        LOG_ERROR("peer endpoints came from non-host... refuse!");
        return;
    }

    u8 connectedCount = 0;
    packet_read(p, &connectedCount, sizeof(u8));
    for (s16 i = 0; i < connectedCount; i++) {
        u8 globalIndex = 0;
        char endpointStr[PEER_ENDPOINT_STR_MAX + 1] = { 0 };
        packet_read(p, &globalIndex, sizeof(u8));
        packet_read_endpoint(p, endpointStr, sizeof(endpointStr));
        if (globalIndex >= MAX_PLAYERS) { continue; }

        u8 localIndex = network_local_index_from_global(globalIndex);
        peer_set_endpoint(localIndex, endpointStr);
    }
    LOG_INFO("received %d peer endpoints", connectedCount);
}

/* --- PEER_JOINED: хост -> всем, новый игрок + его endpoint --- */

void network_send_peer_joined(struct NetworkPlayer* np) {
    SOFT_ASSERT(gNetworkType == NT_HOST);

    struct Packet p = { 0 };
    packet_init(&p, PACKET_PEER_JOINED, true, PLMT_NONE);
    packet_write(&p, &np->globalIndex, sizeof(u8));
    packet_write_endpoint(&p, np->localIndex);
    packet_write(&p, &np->modelIndex, sizeof(u8));
    packet_write(&p, &np->palette,    sizeof(struct PlayerPalette));
    packet_write(&p, &np->name,       sizeof(u8) * MAX_CONFIG_STRING);
    packet_write(&p, &np->discordId,  sizeof(u8) * 64);

    network_send(&p);
    LOG_INFO("sent peer joined for global %d", np->globalIndex);
}

void network_receive_peer_joined(struct Packet* p) {
    if (gNetworkType == NT_HOST) {
        LOG_ERROR("peer joined received as host... refuse!");
        return;
    }

    u8 globalIndex = 0;
    char endpointStr[PEER_ENDPOINT_STR_MAX + 1] = { 0 };
    u8 modelIndex = 0;
    struct PlayerPalette palette = { 0 };
    char playerName[MAX_CONFIG_STRING] = { 0 };
    char discordId[64] = { 0 };
    packet_read(p, &globalIndex,  sizeof(u8));
    packet_read_endpoint(p, endpointStr, sizeof(endpointStr));
    packet_read(p, &modelIndex,   sizeof(u8));
    packet_read(p, &palette,      sizeof(struct PlayerPalette));
    packet_read(p, &playerName,   sizeof(u8) * MAX_CONFIG_STRING);
    packet_read(p, &discordId,    sizeof(u8) * 64);

    if (globalIndex >= MAX_PLAYERS) { return; }
    if (!peer_sender_is_host(p)) {
        LOG_ERROR("peer joined came from non-host... refuse!");
        return;
    }
    /* JOIN ещё не обработан (local player не создан): игрок не создаётся,
     * endpoint'ы придут с PEER_ENDPOINTS/NETWORK_PLAYERS после JOIN. */
    if (gNetworkPlayerLocal == NULL) { return; }
    if (globalIndex == gNetworkPlayerLocal->globalIndex) { return; }

    u8 localIndex = network_player_connected(NPT_PEER, globalIndex, modelIndex, &palette, playerName, discordId);
    peer_set_endpoint(localIndex, endpointStr);
    LOG_INFO("peer joined: global %d at local %d", globalIndex, localIndex);
}

/* --- PEER_LEFT: хост -> всем, игрок ушёл (кик) --- */

void network_send_peer_left(u8 globalIndex) {
    SOFT_ASSERT(gNetworkType == NT_HOST);

    struct Packet p = { 0 };
    packet_init(&p, PACKET_PEER_LEFT, true, PLMT_NONE);
    packet_write(&p, &globalIndex, sizeof(u8));
    network_send(&p);
    LOG_INFO("sent peer left for global %d", globalIndex);
}

void network_receive_peer_left(struct Packet* p) {
    if (gNetworkType == NT_HOST) {
        LOG_ERROR("peer left received as host... refuse!");
        return;
    }

    u8 globalIndex = 0;
    packet_read(p, &globalIndex, sizeof(u8));

    /* P2P phase 8: a former host (global 0) is an ordinary peer now and
     * can be kicked like anyone; only the current host is exempt. */
    if (globalIndex >= MAX_PLAYERS || globalIndex == network_host_global_index()) { return; }
    if (!peer_sender_is_host(p)) {
        LOG_ERROR("peer left came from non-host... refuse!");
        return;
    }

    LOG_INFO("peer left: global %d (host kick)", globalIndex);
    network_player_disconnected(globalIndex);
}
