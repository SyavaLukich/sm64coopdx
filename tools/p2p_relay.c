/* p2p_relay — ретранслятор датаграмм для P2P-транспорта sm64coopdx (фаза 9).
 *
 * Нужен, когда игроки за CGNAT/строгими NAT и прямые соединения не пробиваются:
 * все подключаются ИСХОДЯЩИМИ пакетами к ретранслятору на публичном адресе,
 * и он пересылает датаграммы внутри «комнаты» (код из инвайта).
 *
 * Протокол (все целые — little-endian, как на x86):
 *   клиент -> реле JOIN_ROOM : [room u32][1]
 *   реле -> клиент ASSIGN    : [room u32][2][slot u8]
 *   клиент -> реле DATA      : [room u32][3][destSlot u8][payload...]
 *   реле -> клиент FROM      : [room u32][4][srcSlot u8][payload...]
 * destSlot = 0xFF — broadcast всем остальным членам комнаты.
 * Комната = u32-хеш строки кода (djb2, см. p2p_room_hash в p2p.c);
 * слоты освобождаются после 120 с тишины.
 *
 * Сборка (Linux):   gcc -O2 -std=c99 -o p2p_relay p2p_relay.c
 * Сборка (Windows): этот же файл собирается mingw/zig cc как есть.
 * Запуск:           ./p2p_relay [порт]      (по умолчанию 7779)
 *
 * Игроки указывают адрес реле в конфиге (p2p_relay = IP:порт) или через
 * инвайт вида p2p-relay:IP:ПОРТ:КОД.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <time.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
typedef int socklen_t_win;
#define closesocket_ns(s) closesocket(s)
#else
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#define closesocket_ns(s) close(s)
#define SOCKET int
#define INVALID_SOCKET (-1)
#define SOCKET_ERROR (-1)
#endif

#define RELAY_MAX_ROOMS 1024
#define RELAY_MAX_MEMBERS 64
#define RELAY_IDLE_TIMEOUT 120
#define RELAY_BUF_SIZE 65536

#define MSG_JOIN_ROOM 1
#define MSG_ASSIGN 2
#define MSG_DATA 3
#define MSG_FROM 4

struct RelayMember {
    struct sockaddr_in6 addr;
    bool occupied;
    time_t lastSeen;
};

struct RelayRoom {
    uint32_t code;
    bool inUse;
    struct RelayMember members[RELAY_MAX_MEMBERS];
};

static struct RelayRoom sRooms[RELAY_MAX_ROOMS];
static SOCKET sSocket = INVALID_SOCKET;

static int room_find(uint32_t code) {
    for (int i = 0; i < RELAY_MAX_ROOMS; i++) {
        if (sRooms[i].inUse && sRooms[i].code == code) { return i; }
    }
    return -1;
}

static int room_create(uint32_t code) {
    for (int i = 0; i < RELAY_MAX_ROOMS; i++) {
        if (!sRooms[i].inUse) {
            memset(&sRooms[i], 0, sizeof(sRooms[i]));
            sRooms[i].code = code;
            sRooms[i].inUse = true;
            return i;
        }
    }
    return -1;
}

static bool addr_equal(const struct sockaddr_in6* a, const struct sockaddr_in6* b) {
    return memcmp(a, b, sizeof(struct sockaddr_in6)) == 0;
}

static int member_find(int roomIdx, const struct sockaddr_in6* addr) {
    struct RelayRoom* room = &sRooms[roomIdx];
    for (int i = 0; i < RELAY_MAX_MEMBERS; i++) {
        if (room->members[i].occupied && addr_equal(&room->members[i].addr, addr)) {
            return i;
        }
    }
    return -1;
}

static int member_alloc(int roomIdx) {
    struct RelayRoom* room = &sRooms[roomIdx];
    for (int i = 0; i < RELAY_MAX_MEMBERS; i++) {
        if (!room->members[i].occupied) { return i; }
    }
    return -1;
}

static void send_packet(const struct sockaddr_in6* addr, const uint8_t* data, int len) {
    sendto(sSocket, (const char*)data, len, 0, (struct sockaddr*)addr, sizeof(struct sockaddr_in6));
}

static void sweep_idle(time_t now) {
    for (int r = 0; r < RELAY_MAX_ROOMS; r++) {
        if (!sRooms[r].inUse) { continue; }
        int alive = 0;
        for (int i = 0; i < RELAY_MAX_MEMBERS; i++) {
            struct RelayMember* m = &sRooms[r].members[i];
            if (!m->occupied) { continue; }
            if (difftime(now, m->lastSeen) > RELAY_IDLE_TIMEOUT) {
                printf("[relay] member slot %d left room %u (idle)\n", i, sRooms[r].code);
                fflush(stdout);
                m->occupied = false;
            } else {
                alive++;
            }
        }
        if (alive == 0) {
            memset(&sRooms[r], 0, sizeof(sRooms[r]));
        }
    }
}

static void handle_packet(const struct sockaddr_in6* from, const uint8_t* data, int len, time_t now) {
    if (len < 5) { return; }
    uint32_t roomCode;
    memcpy(&roomCode, data, 4);
    uint8_t type = data[4];

    if (type == MSG_JOIN_ROOM) {
        int roomIdx = room_find(roomCode);
        if (roomIdx < 0) { roomIdx = room_create(roomCode); }
        if (roomIdx < 0) { return; }
        int slot = member_find(roomIdx, from);
        if (slot < 0) {
            slot = member_alloc(roomIdx);
            if (slot < 0) { return; }
            struct RelayMember* m = &sRooms[roomIdx].members[slot];
            m->addr = *from;
            m->occupied = true;
            char ip[INET6_ADDRSTRLEN] = { 0 };
            inet_ntop(AF_INET6, &from->sin6_addr, ip, sizeof(ip));
            printf("[relay] join room %u slot %d from %s:%u\n",
                   roomCode, slot, ip, ntohs(from->sin6_port));
            fflush(stdout);
        }
        sRooms[roomIdx].members[slot].lastSeen = now;
        uint8_t reply[6];
        memcpy(reply, &roomCode, 4);
        reply[4] = MSG_ASSIGN;
        reply[5] = (uint8_t)slot;
        send_packet(from, reply, sizeof(reply));
        return;
    }

    if (type == MSG_DATA) {
        if (len < 6) { return; }
        int roomIdx = room_find(roomCode);
        if (roomIdx < 0) { return; }
        struct RelayRoom* room = &sRooms[roomIdx];
        int srcSlot = member_find(roomIdx, from);
        if (srcSlot < 0) { return; } /* не член комнаты — молча дропаем */
        room->members[srcSlot].lastSeen = now;
        uint8_t destSlot = data[5];

        /* собираем FROM: [room][4][srcSlot][payload...] */
        static uint8_t out[RELAY_BUF_SIZE];
        int outLen = 6 + (len - 6);
        if (outLen > (int)sizeof(out)) { return; }
        memcpy(out, &roomCode, 4);
        out[4] = MSG_FROM;
        out[5] = (uint8_t)srcSlot;
        memcpy(out + 6, data + 6, len - 6);

        if (destSlot == 0xFF) {
            for (int i = 0; i < RELAY_MAX_MEMBERS; i++) {
                if (i != srcSlot && room->members[i].occupied) {
                    send_packet(&room->members[i].addr, out, outLen);
                }
            }
        } else if (destSlot < RELAY_MAX_MEMBERS && room->members[destSlot].occupied) {
            send_packet(&room->members[destSlot].addr, out, outLen);
        }
        return;
    }
    /* неизвестный тип — игнор */
}

int main(int argc, char* argv[]) {
    int port = 7779;
    if (argc > 1) {
        port = atoi(argv[1]);
        if (port <= 0 || port > 65535) {
            fprintf(stderr, "usage: %s [port 1-65535]\n", argv[0]);
            return 1;
        }
    }

#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        fprintf(stderr, "[relay] WSAStartup failed\n");
        return 1;
    }
#endif

    sSocket = socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
    if (sSocket == INVALID_SOCKET) {
        fprintf(stderr, "[relay] socket failed\n");
        return 1;
    }
    int reuse = 1;
    setsockopt(sSocket, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse));
    int v6only = 0;
    setsockopt(sSocket, IPPROTO_IPV6, IPV6_V6ONLY, (const char*)&v6only, sizeof(v6only));

    struct sockaddr_in6 addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin6_family = AF_INET6;
    addr.sin6_port = htons((uint16_t)port);
    addr.sin6_addr = in6addr_any;
    if (bind(sSocket, (struct sockaddr*)&addr, sizeof(addr)) != 0) {
        fprintf(stderr, "[relay] bind port %d failed\n", port);
        return 1;
    }
    printf("[relay] listening on UDP %d (dual-stack)\n", port);
    fflush(stdout);

    static uint8_t buf[RELAY_BUF_SIZE];
    time_t lastSweep = time(NULL);
    for (;;) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(sSocket, &rfds);
        struct timeval tv;
        tv.tv_sec = 1;
        tv.tv_usec = 0;
        int rc = select((int)sSocket + 1, &rfds, NULL, NULL, &tv);
        time_t now = time(NULL);
        if (difftime(now, lastSweep) >= 5) {
            sweep_idle(now);
            lastSweep = now;
        }
        if (rc <= 0) { continue; }
        struct sockaddr_in6 from;
        socklen_t fromLen = sizeof(from);
        int n = recvfrom(sSocket, (char*)buf, sizeof(buf), 0, (struct sockaddr*)&from, &fromLen);
        if (n <= 0) { continue; }
        handle_packet(&from, buf, n, now);
    }
    return 0;
}
