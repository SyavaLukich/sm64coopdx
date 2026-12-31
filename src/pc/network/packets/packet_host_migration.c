#include <stdio.h>
#include "../network.h"
#include "../p2p/p2p.h"
#include "game/save_file.h"
#include "pc/debuglog.h"
#include "pc/utils/misc.h"

/* P2P phase 8: host migration.
 *
 * When the host goes silent, peers drop it on the regular liveness
 * timeout (network_player_update -> network_player_disconnected).
 * Instead of ending the session, the survivors elect a new host:
 * the smallest globalIndex among connected players (self included).
 * The winner promotes itself (gNetworkType = NT_HOST, fresh session
 * token) and announces the takeover with PACKET_HOST_MIGRATION
 * (reliable broadcast, like the phase-4 signaling packets).
 *
 * Announcements carry an epoch (incremented on every accepted
 * migration), the winner's new session token and its player identity
 * (like PEER_JOINED, so a peer whose NETWORK_PLAYERS list raced the
 * announcement can still create the new host's player entry).
 * Peers accept an announcement when its epoch is newer than the
 * current one, or — for simultaneous elections after the same death —
 * when the claimant's globalIndex is smaller than the current host's.
 * The preference order (epoch, then globalIndex) is total, so every
 * peer converges on the same winner regardless of arrival order; a
 * peer that promoted itself in a losing election steps back down to
 * NT_PEER when the winner's announcement arrives.
 *
 * Global indexes never change (sync-id blocks are keyed on them);
 * only the host role moves. Endpoints are untouched, so the mesh
 * stays punched. The save image needs no transfer packet: since
 * phase 5 every peer applies the host's relayed flag changes to its
 * own save buffer, so the winner's buffer is already the canonical
 * image (minus anything the dead host applied but died before
 * relaying — a one-relay window). The winner persists its buffer
 * with save_file_do_save on promotion.
 *
 * Known limits (documented compromises, см. BASELINE.md):
 *  - a partitioned session can briefly have two hosts; the epoch /
 *    globalIndex order picks one winner when the partition heals;
 *  - fresh joins after a migration need the new host's endpoint —
 *    the old invite string still points at the dead host. */

static u32 sHostEpoch = 0;

u32 network_host_epoch(void) { return sHostEpoch; }

void network_host_migration_reset(void) { sHostEpoch = 0; }

static bool host_migration_acceptable(u8 newHostGlobal, u32 epoch) {
    if (gNetworkPlayerHost == NULL) { return epoch > sHostEpoch; }
    if (epoch > sHostEpoch) { return true; }
    /* Same epoch (simultaneous elections after the same death): the
     * smaller globalIndex wins, deterministically, on every peer. */
    return epoch == sHostEpoch && newHostGlobal < gNetworkPlayerHost->globalIndex;
}

void network_send_host_migration(void) {
    SOFT_ASSERT(gNetworkType == NT_HOST);

    u8 newHostGlobal = gNetworkPlayerLocal->globalIndex;
    u64 token = p2p_session_token();

    struct Packet p = { 0 };
    packet_init(&p, PACKET_HOST_MIGRATION, true, PLMT_NONE);
    packet_write(&p, &newHostGlobal, sizeof(u8));
    packet_write(&p, &sHostEpoch,    sizeof(u32));
    packet_write(&p, &token,         sizeof(u64));
    /* Identity, like PEER_JOINED: receivers whose player list raced
     * this announcement create the new host's entry from these. */
    packet_write(&p, &gNetworkPlayerLocal->modelIndex, sizeof(u8));
    packet_write(&p, &gNetworkPlayerLocal->palette,    sizeof(struct PlayerPalette));
    packet_write(&p, &gNetworkPlayerLocal->name,       sizeof(u8) * MAX_CONFIG_STRING);
    packet_write(&p, &gNetworkPlayerLocal->discordId,  sizeof(u8) * 64);
    network_send(&p);
    LOG_INFO("sent host migration: epoch %u, new token generated", sHostEpoch);
}

void network_receive_host_migration(struct Packet* p) {
    u8 newHostGlobal = 0;
    u32 epoch = 0;
    u64 token = 0;
    u8 modelIndex = 0;
    struct PlayerPalette palette = { 0 };
    char playerName[MAX_CONFIG_STRING] = { 0 };
    char discordId[64] = { 0 };
    packet_read(p, &newHostGlobal, sizeof(u8));
    packet_read(p, &epoch,         sizeof(u32));
    packet_read(p, &token,         sizeof(u64));
    packet_read(p, &modelIndex,    sizeof(u8));
    packet_read(p, &palette,       sizeof(struct PlayerPalette));
    packet_read(p, &playerName,    sizeof(u8) * MAX_CONFIG_STRING);
    packet_read(p, &discordId,     sizeof(u8) * 64);

    if (newHostGlobal >= MAX_PLAYERS) { return; }
    if (p->localIndex == UNKNOWN_LOCAL_INDEX) { return; }
    /* The claimant must be the sender (its endpoint was already
     * verified by the transport receive path). */
    if (network_global_index_from_local(p->localIndex) != newHostGlobal) {
        LOG_ERROR("host migration claim for %d from another peer... refuse!", newHostGlobal);
        return;
    }
    if (!host_migration_acceptable(newHostGlobal, epoch)) {
        LOG_INFO("stale host migration (epoch %u, global %d)... ignore", epoch, newHostGlobal);
        return;
    }
    if (gNetworkPlayerLocal == NULL) { return; }

    u8 newHostLocal = network_local_index_from_global(newHostGlobal);
    if (newHostLocal == UNKNOWN_LOCAL_INDEX || newHostLocal == 0) { return; }
    struct NetworkPlayer* newHost = &gNetworkPlayers[newHostLocal];

    /* Demote the previous host's player entry if it is still around
     * (partitioned, not yet timed out here); a timed-out entry is
     * already zeroed by network_player_disconnected. */
    if (gNetworkPlayerHost != NULL && gNetworkPlayerHost->connected
        && gNetworkPlayerHost != newHost) {
        gNetworkPlayerHost->type = NPT_PEER;
    }

    /* Create the winner's entry if the player list raced us (the
     * NPT_PEER mapping puts it in its formula slot; the NPT_HOST
     * branch of network_player_connected is join-time only). */
    if (!newHost->connected) {
        u8 createdLocal = network_player_connected(NPT_PEER, newHostGlobal, modelIndex, &palette, playerName, discordId);
        if (createdLocal != UNKNOWN_LOCAL_INDEX) { newHostLocal = createdLocal; }
        newHost = &gNetworkPlayers[newHostLocal];
    }

    bool wasHost = (gNetworkType == NT_HOST);
    sHostEpoch = epoch;

    newHost->type = NPT_HOST;
    /* The sender just proved liveness with this very packet. */
    newHost->connected = true;
    newHost->lastReceived = clock_elapsed();
    gNetworkPlayerHost = newHost;

    if (wasHost) {
        /* We promoted ourselves in a losing election — step down. */
        gNetworkType = NT_PEER;
        LOG_INFO("stepping down as host (migration to global %d)", newHostGlobal);
    }
    p2p_accept_new_host(newHostLocal, token);
    LOG_INFO("host migration accepted: new host global %d, epoch %u", newHostGlobal, epoch);
}

static void host_migration_promote_self(void) {
    sHostEpoch++;
    gNetworkType = NT_HOST;
    gNetworkPlayerHost = gNetworkPlayerLocal;
    p2p_promote_to_host();
    /* Persist the converged save buffer as the canonical image
     * (peers apply host relays locally since phase 5). As NT_HOST,
     * save_file_do_save now really writes the EEPROM. */
    save_file_do_save(gCurrSaveFileNum, FALSE);
    network_send_host_migration();
    LOG_INFO("promoted to host (epoch %u)", sHostEpoch);
}

void network_host_migration_on_host_lost(void) {
    if (gNetworkType != NT_PEER || gNetworkPlayerLocal == NULL) { return; }

    /* Election: smallest globalIndex among connected players, self
     * included. (get_network_player_smallest_global is level-scoped
     * object ownership, not session-wide — not reusable here.)
     * Every peer with the same connected set picks the same winner;
     * transient disagreements resolve via epoch + globalIndex. */
    u8 bestGlobal = UNKNOWN_GLOBAL_INDEX;
    for (s32 i = 0; i < MAX_PLAYERS; i++) {
        struct NetworkPlayer* np = &gNetworkPlayers[i];
        if (!np->connected) { continue; }
        if (bestGlobal == UNKNOWN_GLOBAL_INDEX || np->globalIndex < bestGlobal) {
            bestGlobal = np->globalIndex;
        }
    }
    if (bestGlobal == UNKNOWN_GLOBAL_INDEX) { return; }

    if (bestGlobal == gNetworkPlayerLocal->globalIndex) {
        host_migration_promote_self();
    } else {
        LOG_INFO("host lost; election winner is global %d, awaiting announcement", bestGlobal);
    }
}
