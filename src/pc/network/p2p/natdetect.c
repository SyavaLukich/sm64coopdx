#include "natdetect.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef P2P_NAT_STANDALONE
#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#define closesocket(fd) close(fd)
#define SOCKET_LAST_ERROR errno
#define RX_ADDR_SIZE_TYPE socklen_t
#define NAT_LOG(...) do { fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } while (0)
#else
#ifndef _WIN32
#include <strings.h>
#endif
#include "pc/debuglog.h"
#define NAT_LOG(...) LOG_INFO(__VA_ARGS__)
#endif

/* --- состояние --- */

static enum P2PNatStatus sStatus = P2P_NAT_UNKNOWN;
static char sInviteIp[64] = { 0 };
static uint16_t sInvitePort = 0; /* 0 = слушающий порт игры */
static char sIpv6[64] = { 0 };
static uint16_t sDetectedPort = 0;
static bool sDetected = false;

/* --- утилиты --- */

static bool parse_ipv4(const char* str, uint8_t octets[4]) {
    if (str == NULL) { return false; }
    unsigned int a = 0, b = 0, c = 0, d = 0;
    char extra = 0;
    if (sscanf(str, "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra) != 4) { return false; }
    if (a > 255 || b > 255 || c > 255 || d > 255) { return false; }
    octets[0] = (uint8_t)a; octets[1] = (uint8_t)b; octets[2] = (uint8_t)c; octets[3] = (uint8_t)d;
    return true;
}

/* Публичный ли IPv4 (не приватный, не 100.64/10, не служебный). */
static bool ipv4_is_public(const uint8_t o[4]) {
    if (o[0] == 0 || o[0] == 10 || o[0] == 127) { return false; }
    if (o[0] == 172 && o[1] >= 16 && o[1] <= 31) { return false; }
    if (o[0] == 192 && o[1] == 168) { return false; }
    if (o[0] == 100 && o[1] >= 64 && o[1] <= 127) { return false; } /* CGNAT shared */
    if (o[0] == 169 && o[1] == 254) { return false; }               /* link-local */
    if (o[0] == 192 && o[1] == 0 && o[2] == 0) { return false; }    /* 192.0.0/24 special */
    if (o[0] >= 224) { return false; }                              /* multicast/reserved */
    return true;
}

static void set_sock_timeout(SOCKET sock, int ms) {
#ifdef _WIN32
    DWORD tv = (DWORD)ms;
#else
    struct timeval tv;
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
#endif
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof(tv));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tv, sizeof(tv));
}

static void rand_bytes(uint8_t* buf, size_t len) {
    static bool seeded = false;
    if (!seeded) {
        seeded = true;
        srand((unsigned int)time(NULL) ^ (unsigned int)(uintptr_t)buf ^ (unsigned int)(uintptr_t)&seeded);
    }
    for (size_t i = 0; i < len; i++) {
        buf[i] = (uint8_t)(rand() & 0xff);
    }
}

/* --- STUN (RFC 5389, только Binding Request/Response) --- */

#define STUN_MAGIC_COOKIE 0x2112A442u
#define STUN_BINDING_REQUEST 0x0001
#define STUN_BINDING_RESPONSE 0x0101
#define STUN_ATTR_MAPPED 0x0001
#define STUN_ATTR_XOR_MAPPED 0x0020

bool p2p_nat_parse_stun_response(const uint8_t* data, uint16_t length,
                                 const uint8_t txnId[12],
                                 char* ipOut, uint16_t ipOutSize, uint16_t* portOut) {
    if (data == NULL || length < 20) { return false; }
    uint16_t msgType = (uint16_t)((data[0] << 8) | data[1]);
    if (msgType != STUN_BINDING_RESPONSE) { return false; }
    uint16_t msgLen = (uint16_t)((data[2] << 8) | data[3]);
    if (20 + msgLen > length) { return false; }
    uint32_t cookie = ((uint32_t)data[4] << 24) | ((uint32_t)data[5] << 16) |
                      ((uint32_t)data[6] << 8) | (uint32_t)data[7];
    if (cookie != STUN_MAGIC_COOKIE) { return false; }
    if (memcmp(data + 8, txnId, 12) != 0) { return false; }

    const uint8_t* mappedVal = NULL;
    bool isXor = false;
    uint16_t off = 20;
    uint16_t end = (uint16_t)(20 + msgLen);
    while ((uint16_t)(off + 4) <= end) {
        uint16_t attrType = (uint16_t)((data[off] << 8) | data[off + 1]);
        uint16_t attrLen = (uint16_t)((data[off + 2] << 8) | data[off + 3]);
        if ((uint16_t)(off + 4 + attrLen) > end) { break; }
        if (attrType == STUN_ATTR_XOR_MAPPED || attrType == STUN_ATTR_MAPPED) {
            /* предпочитаем XOR-вариант: если уже нашли обычный — не перезаписываем */
            if (mappedVal == NULL || attrType == STUN_ATTR_XOR_MAPPED) {
                mappedVal = data + off + 4;
                isXor = (attrType == STUN_ATTR_XOR_MAPPED);
                if (isXor) { break; }
            }
        }
        off = (uint16_t)(off + 4 + ((attrLen + 3) & ~3));
    }
    if (mappedVal == NULL) { return false; }
    /* значение: 1 байт 0, 1 байт family (1=IPv4), порт u16, адрес */
    if (mappedVal[1] != 1) { return false; } /* только IPv4 mapped */
    uint16_t port = (uint16_t)((mappedVal[2] << 8) | mappedVal[3]);
    uint8_t ip[4];
    memcpy(ip, mappedVal + 4, 4);
    if (isXor) {
        port = (uint16_t)(port ^ (uint16_t)(STUN_MAGIC_COOKIE >> 16));
        ip[0] ^= (uint8_t)(STUN_MAGIC_COOKIE >> 24);
        ip[1] ^= (uint8_t)(STUN_MAGIC_COOKIE >> 16);
        ip[2] ^= (uint8_t)(STUN_MAGIC_COOKIE >> 8);
        ip[3] ^= (uint8_t)STUN_MAGIC_COOKIE;
    }
    snprintf(ipOut, ipOutSize, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
    if (portOut) { *portOut = port; }
    return true;
}

/* Один STUN-запрос через сокет sock на уже разрешённый IPv4-адрес сервера. */
static bool stun_probe_once(SOCKET sock, const struct sockaddr_in* server,
                            bool blockingSock, char* ipOut, uint16_t ipOutSize, uint16_t* portOut) {
    uint8_t req[20];
    uint8_t txnId[12];
    rand_bytes(txnId, sizeof(txnId));
    memset(req, 0, sizeof(req));
    req[0] = (uint8_t)(STUN_BINDING_REQUEST >> 8);
    req[1] = (uint8_t)STUN_BINDING_REQUEST;
    /* длина 0, кука, транз. id */
    req[4] = (uint8_t)(STUN_MAGIC_COOKIE >> 24);
    req[5] = (uint8_t)(STUN_MAGIC_COOKIE >> 16);
    req[6] = (uint8_t)(STUN_MAGIC_COOKIE >> 8);
    req[7] = (uint8_t)STUN_MAGIC_COOKIE;
    memcpy(req + 8, txnId, 12);

    /* серверный адрес в форме игровой dual-stack машины работает в обоих случаях */
    struct sockaddr_in6 dest6;
    memset(&dest6, 0, sizeof(dest6));
    dest6.sin6_family = AF_INET6;
    dest6.sin6_port = server->sin_port;
    dest6.sin6_addr.s6_addr[10] = 0xff;
    dest6.sin6_addr.s6_addr[11] = 0xff;
    memcpy(dest6.sin6_addr.s6_addr + 12, &server->sin_addr, 4);

    int sent;
    if (blockingSock) {
        sent = sendto(sock, (const char*)req, sizeof(req), 0, (struct sockaddr*)server, sizeof(*server));
    } else {
        sent = sendto(sock, (const char*)req, sizeof(req), 0, (struct sockaddr*)&dest6, sizeof(dest6));
    }
    if (sent < 0) { return false; }

    uint8_t resp[512];
    int rcvd = -1;
    if (blockingSock) {
        struct sockaddr_in from;
        RX_ADDR_SIZE_TYPE fromLen = sizeof(from);
        rcvd = recvfrom(sock, (char*)resp, sizeof(resp), 0, (struct sockaddr*)&from, &fromLen);
    } else {
        /* Главный игровой сокет: чужие пакеты (JOIN/PUNCH прилетевшие во
         * время пробы) НЕ консумируем — смотрим MSG_PEEK'ом и забираем
         * только свой STUN-ответ; остальное останется игровому циклу. */
        for (int slice = 0; slice < 6 && rcvd < 0; slice++) {
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(sock, &rfds);
            struct timeval tv;
            tv.tv_sec = 0;
            tv.tv_usec = 100 * 1000;
            if (select((int)sock + 1, &rfds, NULL, NULL, &tv) <= 0) { continue; }
            struct sockaddr_in6 from6;
            RX_ADDR_SIZE_TYPE fromLen = sizeof(from6);
            int peeked = recvfrom(sock, (char*)resp, sizeof(resp), MSG_PEEK, (struct sockaddr*)&from6, &fromLen);
            if (peeked < 20) { continue; }
            if (!p2p_nat_parse_stun_response(resp, (uint16_t)peeked, txnId, ipOut, ipOutSize, portOut)) {
                continue; /* не наш STUN-ответ — не трогаем пакет */
            }
            /* наш ответ: забираем по-настоящему */
            fromLen = sizeof(from6);
            rcvd = recvfrom(sock, (char*)resp, sizeof(resp), 0, (struct sockaddr*)&from6, &fromLen);
        }
        if (rcvd >= 20) {
            return p2p_nat_parse_stun_response(resp, (uint16_t)rcvd, txnId, ipOut, ipOutSize, portOut);
        }
        return false;
    }
    if (rcvd < 20) { return false; }
    return p2p_nat_parse_stun_response(resp, (uint16_t)rcvd, txnId, ipOut, ipOutSize, portOut);
}

static bool stun_detect(SOCKET mainSock, const char* lanIp, uint16_t port,
                        char* ipOut, uint16_t ipOutSize, uint16_t* portOut) {
    static const char* servers[2] = { "stun.l.google.com", "stun1.l.google.com" };

    /* сокет для пробы: главный, если есть; иначе отдельный на lanIp:port */
    SOCKET sock = mainSock;
    bool ownSock = false;
    bool blockingSock = false;
    if (sock == INVALID_SOCKET) {
        sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (sock == INVALID_SOCKET) { return false; }
        ownSock = true;
        blockingSock = true;
        int reuse = 1;
        setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse));
        struct sockaddr_in local;
        memset(&local, 0, sizeof(local));
        local.sin_family = AF_INET;
        local.sin_port = htons(port);
        if (lanIp && lanIp[0] && inet_pton(AF_INET, lanIp, &local.sin_addr) == 1) {
            /* личный сокет на том же порте, что будет слушать игра */
            if (bind(sock, (struct sockaddr*)&local, sizeof(local)) != 0) {
                /* порт занят (игра уже слушает) — эфемерный порт всё равно даст mapped IP */
                memset(&local.sin_addr, 0, sizeof(local.sin_addr));
                local.sin_port = 0;
                bind(sock, (struct sockaddr*)&local, sizeof(local));
            }
        }
        set_sock_timeout(sock, 600);
    }

    bool ok = false;
    for (int i = 0; i < 2 && !ok; i++) {
        struct addrinfo hints;
        struct addrinfo* result = NULL;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;
        if (getaddrinfo(servers[i], "19302", &hints, &result) != 0 || result == NULL) {
            if (result) { freeaddrinfo(result); }
            continue;
        }
        struct sockaddr_in server;
        memcpy(&server, result->ai_addr, sizeof(server));
        freeaddrinfo(result);
        ok = stun_probe_once(sock, &server, blockingSock, ipOut, ipOutSize, portOut);
        if (ok) {
            NAT_LOG("p2p-nat: STUN mapped endpoint %s:%u", ipOut, *portOut);
        }
    }
    if (ownSock) { closesocket(sock); }
    return ok;
}

/* --- IPv6: глобальный адрес исходящего интерфейса (connect-трюк) --- */

static bool ipv6_detect(char* ipOut, uint16_t ipOutSize) {
    SOCKET sock = socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == INVALID_SOCKET) { return false; }

    struct sockaddr_in6 dest;
    memset(&dest, 0, sizeof(dest));
    dest.sin6_family = AF_INET6;
    dest.sin6_port = htons(80);
    /* 2606:4700:4700::1111 (Cloudflare DNS) — только для выбора интерфейса, пакет не уходит */
    inet_pton(AF_INET6, "2606:4700:4700::1111", &dest.sin6_addr);

    bool ok = false;
    if (connect(sock, (struct sockaddr*)&dest, sizeof(dest)) == 0) {
        struct sockaddr_in6 local;
        RX_ADDR_SIZE_TYPE len = sizeof(local);
        memset(&local, 0, sizeof(local));
        if (getsockname(sock, (struct sockaddr*)&local, &len) == 0) {
            const uint8_t* b = local.sin6_addr.s6_addr;
            /* глобальный unicast: 2000::/3; отсекаем ::1, fe80::/10, fc00::/7, ff00::/8 */
            if ((b[0] & 0xe0) == 0x20) {
                if (inet_ntop(AF_INET6, &local.sin6_addr, ipOut, ipOutSize) != NULL) {
                    ok = true;
                }
            }
        }
    }
    closesocket(sock);
    return ok;
}

/* --- Мини-HTTP (только для UPnP) --- */

static int http_request(const char* host, uint16_t port, const char* request, int reqLen,
                        char* respBuf, int respCap, int idleTimeoutMs) {
    struct addrinfo hints;
    struct addrinfo* result = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    char portStr[8];
    snprintf(portStr, sizeof(portStr), "%u", port);
    if (getaddrinfo(host, portStr, &hints, &result) != 0 || result == NULL) {
        if (result) { freeaddrinfo(result); }
        return -1;
    }
    SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
    if (sock == INVALID_SOCKET) { freeaddrinfo(result); return -1; }
    set_sock_timeout(sock, 1500);
    int rc = connect(sock, result->ai_addr, (int)result->ai_addrlen);
    freeaddrinfo(result);
    if (rc != 0) { closesocket(sock); return -1; }
    set_sock_timeout(sock, idleTimeoutMs);

    int sent = 0;
    while (sent < reqLen) {
        int n = send(sock, request + sent, reqLen - sent, 0);
        if (n <= 0) { closesocket(sock); return -1; }
        sent += n;
    }
    int total = 0;
    while (total < respCap - 1) {
        int n = recv(sock, respBuf + total, respCap - 1 - total, 0);
        if (n <= 0) { break; } /* закрытие или idle-таймаут — считаем ответ полным */
        total += n;
    }
    respBuf[total] = '\0';
    closesocket(sock);
    return total;
}

int p2p_nat_http_extract_body(const char* response, int respLen, char* bodyOut, int bodyCap) {
    if (response == NULL || respLen <= 0 || bodyCap <= 0) { return -1; }
    /* заголовки кончаются пустой строкой */
    const char* hdrEnd = NULL;
    int hdrLen = 0;
    for (int i = 0; i + 3 < respLen; i++) {
        if (response[i] == '\r' && response[i + 1] == '\n' && response[i + 2] == '\r' && response[i + 3] == '\n') {
            hdrEnd = response + i + 4;
            hdrLen = i + 4;
            break;
        }
    }
    if (hdrEnd == NULL) {
        for (int i = 0; i + 1 < respLen; i++) {
            if (response[i] == '\n' && response[i + 1] == '\n') { hdrEnd = response + i + 2; hdrLen = i + 2; break; }
        }
    }
    if (hdrEnd == NULL) { return -1; }
    int bodyLen = respLen - hdrLen;

    /* chunked? */
    bool chunked = false;
    {
        char head[1024];
        int hn = hdrLen < (int)sizeof(head) - 1 ? hdrLen : (int)sizeof(head) - 1;
        memcpy(head, response, hn);
        head[hn] = '\0';
        for (int i = 0; head[i]; i++) { head[i] = (char)tolower((unsigned char)head[i]); }
        if (strstr(head, "transfer-encoding:") != NULL && strstr(head, "chunked") != NULL) {
            chunked = true;
        }
    }
    if (!chunked) {
        int copyLen = bodyLen < bodyCap - 1 ? bodyLen : bodyCap - 1;
        memcpy(bodyOut, hdrEnd, copyLen);
        bodyOut[copyLen] = '\0';
        return copyLen;
    }
    /* dechunk */
    int outLen = 0;
    const char* p = hdrEnd;
    const char* end = response + respLen;
    while (p < end) {
        char* lineEnd = NULL;
        long chunkSize = strtol(p, &lineEnd, 16);
        if (lineEnd == p || chunkSize < 0) { break; }
        /* пропуск до конца строки чанка */
        const char* data = strchr(lineEnd, '\n');
        if (data == NULL) { break; }
        data++;
        if (chunkSize == 0) { break; }
        if (data + chunkSize > end) { chunkSize = (long)(end - data); }
        if (outLen + chunkSize >= bodyCap - 1) { chunkSize = (bodyCap - 1) - outLen; }
        memcpy(bodyOut + outLen, data, (size_t)chunkSize);
        outLen += (int)chunkSize;
        p = data + chunkSize;
        /* CRLF после чанка */
        if (p + 1 < end && p[0] == '\r' && p[1] == '\n') { p += 2; }
        else if (p < end && p[0] == '\n') { p += 1; }
        if (chunkSize == 0) { break; }
    }
    bodyOut[outLen] = '\0';
    return outLen;
}

/* --- UPnP IGD --- */

bool p2p_nat_xml_value(const char* xml, const char* tag, char* out, uint16_t outSize) {
    if (xml == NULL || tag == NULL || outSize == 0) { return false; }
    char openTag[64];
    char closeTag[64];
    snprintf(openTag, sizeof(openTag), "<%s>", tag);
    snprintf(closeTag, sizeof(closeTag), "</%s>", tag);
    const char* start = strstr(xml, openTag);
    if (start == NULL) { return false; }
    start += strlen(openTag);
    const char* stop = strstr(start, closeTag);
    if (stop == NULL) { return false; }
    /* трим пробелов по краям */
    while (start < stop && (*start == ' ' || *start == '\t' || *start == '\r' || *start == '\n')) { start++; }
    while (stop > start && (stop[-1] == ' ' || stop[-1] == '\t' || stop[-1] == '\r' || stop[-1] == '\n')) { stop--; }
    size_t len = (size_t)(stop - start);
    if (len >= outSize) { len = outSize - 1; }
    memcpy(out, start, len);
    out[len] = '\0';
    return true;
}

bool p2p_nat_parse_upnp_device(const char* xml, char* controlUrlOut, uint16_t outSize) {
    if (xml == NULL || controlUrlOut == NULL || outSize == 0) { return false; }
    /* предпочитаем WANIPConnection, затем WANPPPConnection; controlURL
     * ищем от конца совпавшего <serviceType> (внутри того же <service>). */
    static const char* prefs[2] = { "WANIPConnection", "WANPPPConnection" };
    for (int p = 0; p < 2; p++) {
        const char* cursor = xml;
        while ((cursor = strstr(cursor, "<serviceType>")) != NULL) {
            cursor += strlen("<serviceType>");
            const char* end = strstr(cursor, "</serviceType>");
            if (end == NULL) { break; }
            size_t len = (size_t)(end - cursor);
            if (len < 128) {
                char value[128];
                memcpy(value, cursor, len);
                value[len] = '\0';
                if (strstr(value, prefs[p]) != NULL) {
                    if (p2p_nat_xml_value(end, "controlURL", controlUrlOut, outSize)) {
                        return true;
                    }
                }
            }
            cursor = end;
        }
    }
    return false;
}

/* Разобрать URL http://host[:port]/path. Возвращает false на мусоре/не-http. */
static bool parse_http_url(const char* url, char* hostOut, uint16_t hostCap,
                           uint16_t* portOut, char* pathOut, uint16_t pathCap) {
    if (url == NULL) { return false; }
    const char* p = url;
    if (strncasecmp(p, "http://", 7) != 0) { return false; }
    p += 7;
    const char* slash = strchr(p, '/');
    const char* colon = strchr(p, ':');
    const char* hostEnd = slash ? slash : p + strlen(p);
    *portOut = 80;
    if (colon != NULL && (slash == NULL || colon < slash)) {
        hostEnd = colon;
        *portOut = (uint16_t)atoi(colon + 1);
    }
    size_t hostLen = (size_t)(hostEnd - p);
    if (hostLen == 0 || hostLen >= hostCap) { return false; }
    memcpy(hostOut, p, hostLen);
    hostOut[hostLen] = '\0';
    const char* path = slash ? slash : "/";
    if (strlen(path) >= pathCap) { return false; }
    strcpy(pathOut, path);
    return true;
}

/* SSDP-discovery: LOCATION первого откликавшегося IGD. */
static bool upnp_discover(const char* lanIp, char* locationOut, uint16_t outSize) {
    SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == INVALID_SOCKET) { return false; }
    int reuse = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse));
    if (lanIp && lanIp[0]) {
        struct sockaddr_in local;
        memset(&local, 0, sizeof(local));
        local.sin_family = AF_INET;
        inet_pton(AF_INET, lanIp, &local.sin_addr);
        bind(sock, (struct sockaddr*)&local, sizeof(local));
    }
    struct sockaddr_in dest;
    memset(&dest, 0, sizeof(dest));
    dest.sin_family = AF_INET;
    dest.sin_port = htons(1900);
    inet_pton(AF_INET, "239.255.255.250", &dest.sin_addr);

    static const char* sts[2] = {
        "urn:schemas-upnp-org:device:InternetGatewayDevice:1",
        "urn:schemas-upnp-org:device:InternetGatewayDevice:2",
    };
    char req[512];
    for (int i = 0; i < 2; i++) {
        int reqLen = snprintf(req, sizeof(req),
            "M-SEARCH * HTTP/1.1\r\n"
            "HOST: 239.255.255.250:1900\r\n"
            "MAN: \"ssdp:discover\"\r\n"
            "MX: 1\r\n"
            "ST: %s\r\n"
            "\r\n", sts[i]);
        sendto(sock, req, reqLen, 0, (struct sockaddr*)&dest, sizeof(dest));
    }

    bool found = false;
    struct timeval deadline;
    deadline.tv_sec = 0;
    deadline.tv_usec = 900 * 1000;
    char buf[2048];
    while (!found) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(sock, &rfds);
        struct timeval tv = deadline;
        if (select((int)sock + 1, &rfds, NULL, NULL, &tv) <= 0) { break; }
        struct sockaddr_in from;
        RX_ADDR_SIZE_TYPE fromLen = sizeof(from);
        int n = recvfrom(sock, buf, sizeof(buf) - 1, 0, (struct sockaddr*)&from, &fromLen);
        if (n <= 0) { break; }
        buf[n] = '\0';
        /* заголовок LOCATION: (регистр не важен) */
        for (int i = 0; buf[i]; i++) {
            if (strncasecmp(buf + i, "LOCATION:", 9) == 0) {
                const char* v = buf + i + 9;
                while (*v == ' ' || *v == '\t') { v++; }
                const char* e = v;
                while (*e && *e != '\r' && *e != '\n') { e++; }
                size_t len = (size_t)(e - v);
                if (len >= outSize) { len = outSize - 1; }
                memcpy(locationOut, v, len);
                locationOut[len] = '\0';
                found = true;
                break;
            }
        }
        deadline.tv_usec = 250 * 1000; /* после первого пакета ждём совсем коротко */
    }
    closesocket(sock);
    return found;
}

/* SOAP-вызов: возвращает true при HTTP 200 без <errorCode>. */
static bool upnp_soap(const char* host, uint16_t port, const char* path,
                      const char* serviceType, const char* action, const char* innerArgs,
                      char* respBody, int respCap) {
    char body[1024];
    int bodyLen = snprintf(body, sizeof(body),
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
        "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">"
        "<s:Body><u:%s xmlns:u=\"%s\">%s</u:%s></s:Body></s:Envelope>",
        action, serviceType, innerArgs ? innerArgs : "", action);
    char soapAction[256];
    snprintf(soapAction, sizeof(soapAction), "\"%s#%s\"", serviceType, action);
    char req[2048];
    int reqLen = snprintf(req, sizeof(req),
        "POST %s HTTP/1.1\r\n"
        "Host: %s:%u\r\n"
        "Content-Type: text/xml; charset=\"utf-8\"\r\n"
        "Content-Length: %d\r\n"
        "SOAPAction: %s\r\n"
        "Connection: close\r\n"
        "\r\n",
        path, host, port, bodyLen, soapAction);
    memcpy(req + reqLen, body, bodyLen);
    reqLen += bodyLen;

    char resp[8192];
    int respLen = http_request(host, port, req, reqLen, resp, sizeof(resp), 400);
    if (respLen < 0) { return false; }
    if (strstr(resp, " 200") == NULL) { return false; }
    int blen = p2p_nat_http_extract_body(resp, respLen, respBody, respCap);
    if (blen < 0) { return false; }
    return strstr(respBody, "errorCode") == NULL;
}

/* Полный UPnP: внешний IP (+проброс порта, если внешний IP публичный). */
static bool upnp_detect(const char* lanIp, uint16_t port, bool allowMapping,
                        char* extIpOut, uint16_t extIpSize, bool* forwardedOut) {
    *forwardedOut = false;
    char location[512] = { 0 };
    if (!upnp_discover(lanIp, location, sizeof(location))) {
        NAT_LOG("p2p-nat: UPnP IGD not found");
        return false;
    }
    char host[128];
    char path[512];
    uint16_t httpPort;
    if (!parse_http_url(location, host, sizeof(host), &httpPort, path, sizeof(path))) {
        return false;
    }
    char getReq[1024];
    int getLen = snprintf(getReq, sizeof(getReq),
        "GET %s HTTP/1.1\r\nHost: %s:%u\r\nConnection: close\r\nAccept: text/xml\r\n\r\n",
        path, host, httpPort);
    char resp[32768];
    int respLen = http_request(host, httpPort, getReq, getLen, resp, sizeof(resp), 400);
    if (respLen < 0) { return false; }
    char xml[32768];
    if (p2p_nat_http_extract_body(resp, respLen, xml, sizeof(xml)) < 0) { return false; }

    char controlUrl[512] = { 0 };
    if (!p2p_nat_parse_upnp_device(xml, controlUrl, sizeof(controlUrl))) {
        NAT_LOG("p2p-nat: no WAN connection service in IGD description");
        return false;
    }
    /* serviceType нужен для SOAPAction: предпочитаем WANIPConnection,
     * иначе WANPPPConnection (тот же приоритет, что в parse_upnp_device). */
    char serviceType[128] = { 0 };
    {
        char pppCandidate[128] = { 0 };
        const char* cursor = xml;
        while ((cursor = strstr(cursor, "<serviceType>")) != NULL) {
            cursor += strlen("<serviceType>");
            const char* end = strstr(cursor, "</serviceType>");
            if (end == NULL) { break; }
            size_t len = (size_t)(end - cursor);
            if (len < sizeof(serviceType)) {
                char value[128];
                memcpy(value, cursor, len);
                value[len] = '\0';
                if (strstr(value, "WANIPConnection") != NULL) {
                    strcpy(serviceType, value);
                    break;
                }
                if (pppCandidate[0] == '\0' && strstr(value, "WANPPPConnection") != NULL) {
                    strcpy(pppCandidate, value);
                }
            }
            cursor = end;
        }
        if (serviceType[0] == '\0') { strcpy(serviceType, pppCandidate); }
    }
    if (serviceType[0] == '\0') { return false; }

    /* эффективный control URL */
    char ctrlHost[128];
    char ctrlPath[512];
    uint16_t ctrlPort = httpPort;
    if (strncasecmp(controlUrl, "http://", 7) == 0) {
        if (!parse_http_url(controlUrl, ctrlHost, sizeof(ctrlHost), &ctrlPort, ctrlPath, sizeof(ctrlPath))) {
            return false;
        }
    } else if (controlUrl[0] == '/') {
        char urlBase[512] = { 0 };
        if (p2p_nat_xml_value(xml, "URLBase", urlBase, sizeof(urlBase)) && urlBase[0]) {
            char joined[768];
            snprintf(joined, sizeof(joined), "%s%s", urlBase, controlUrl + 1);
            /* двойной слеш на стыке допустим для большинства роутеров, но почистим */
            if (!parse_http_url(joined, ctrlHost, sizeof(ctrlHost), &ctrlPort, ctrlPath, sizeof(ctrlPath))) {
                return false;
            }
        } else {
            strcpy(ctrlHost, host);
            if (strlen(controlUrl) >= sizeof(ctrlPath)) { return false; }
            strcpy(ctrlPath, controlUrl);
        }
    } else {
        return false;
    }

    char soapBody[4096];
    if (!upnp_soap(ctrlHost, ctrlPort, ctrlPath, serviceType, "GetExternalIPAddress", "", soapBody, sizeof(soapBody))) {
        NAT_LOG("p2p-nat: GetExternalIPAddress failed");
        return false;
    }
    if (!p2p_nat_xml_value(soapBody, "NewExternalIPAddress", extIpOut, extIpSize)) {
        return false;
    }
    NAT_LOG("p2p-nat: UPnP external IP %s", extIpOut);

    uint8_t octets[4];
    if (allowMapping && parse_ipv4(extIpOut, octets) && ipv4_is_public(octets)) {
        char args[512];
        snprintf(args, sizeof(args),
            "<NewRemoteHost></NewRemoteHost>"
            "<NewExternalPort>%u</NewExternalPort>"
            "<NewProtocol>UDP</NewProtocol>"
            "<NewInternalPort>%u</NewInternalPort>"
            "<NewInternalClient>%s</NewInternalClient>"
            "<NewEnabled>1</NewEnabled>"
            "<NewPortMappingDescription>sm64coopdx-p2p</NewPortMappingDescription>"
            "<NewLeaseDuration>3600</NewLeaseDuration>",
            port, port, lanIp ? lanIp : "");
        char mapBody[1024];
        if (upnp_soap(ctrlHost, ctrlPort, ctrlPath, serviceType, "AddPortMapping", args, mapBody, sizeof(mapBody))) {
            NAT_LOG("p2p-nat: UPnP port mapping UDP %u added", port);
            *forwardedOut = true;
        } else {
            NAT_LOG("p2p-nat: AddPortMapping failed");
        }
    }
    return true;
}

/* --- публичный вход --- */

void p2p_nat_reset(void) {
    sStatus = P2P_NAT_UNKNOWN;
    sInviteIp[0] = '\0';
    sInvitePort = 0;
    sIpv6[0] = '\0';
    sDetectedPort = 0;
    sDetected = false;
}

bool p2p_nat_detected_for_port(uint16_t port) {
    return sDetected && sDetectedPort == port;
}

void p2p_nat_detect(uint16_t port, const char* lanIp, SOCKET mainSock, bool allowUpnp) {
    if (p2p_nat_detected_for_port(port)) { return; }
    if (port == 0) { port = 7777; }

    sInviteIp[0] = '\0';
    sInvitePort = 0;
    sStatus = P2P_NAT_UNKNOWN;

    char mappedIp[64] = { 0 };
    uint16_t mappedPort = 0;
    bool haveMapped = stun_detect(mainSock, lanIp, port, mappedIp, sizeof(mappedIp), &mappedPort);

    char extIp[64] = { 0 };
    bool forwarded = false;
    bool haveExt = false;
#ifndef P2P_NAT_NO_UPNP
    if (allowUpnp && lanIp && lanIp[0]) {
        haveExt = upnp_detect(lanIp, port, true, extIp, sizeof(extIp), &forwarded);
    }
#endif

    bool have6 = ipv6_detect(sIpv6, sizeof(sIpv6));

    uint8_t oct[4];
    bool mappedPublic = haveMapped && parse_ipv4(mappedIp, oct) && ipv4_is_public(oct);
    bool extPublic = haveExt && parse_ipv4(extIp, oct) && ipv4_is_public(oct);
    bool cgnatSuspect = false;
    if (haveExt && parse_ipv4(extIp, oct) && !ipv4_is_public(oct)) { cgnatSuspect = true; }
    if (haveMapped && parse_ipv4(mappedIp, oct) && !ipv4_is_public(oct)) { cgnatSuspect = true; }

    if (have6) {
        sStatus = P2P_NAT_IPV6;
        strcpy(sInviteIp, sIpv6);
        sInvitePort = 0;
    } else if (forwarded && extPublic) {
        sStatus = P2P_NAT_FORWARDED;
        strcpy(sInviteIp, extIp);
        sInvitePort = 0;
    } else if (extPublic && haveMapped && mappedPublic && strcmp(extIp, mappedIp) == 0) {
        /* роутер без UPnP-проброса, но мы снаружи совпали (DMZ/прямой) */
        sStatus = P2P_NAT_MAPPED;
        strcpy(sInviteIp, mappedIp);
        sInvitePort = mappedPort;
    } else if (mappedPublic) {
        sStatus = P2P_NAT_MAPPED;
        strcpy(sInviteIp, mappedIp);
        sInvitePort = mappedPort;
    } else if (cgnatSuspect) {
        sStatus = P2P_NAT_CGNAT;
    } else {
        sStatus = P2P_NAT_UNKNOWN;
    }

    sDetected = true;
    sDetectedPort = port;
    NAT_LOG("p2p-nat: status=%d invite=%s:%u (mapped=%s ext=%s v6=%s)",
            (int)sStatus, sInviteIp[0] ? sInviteIp : "(lan)", sInvitePort ? sInvitePort : port,
            haveMapped ? mappedIp : "-", haveExt ? extIp : "-", have6 ? sIpv6 : "-");
}

enum P2PNatStatus p2p_nat_status(void) { return sStatus; }
const char* p2p_nat_invite_ip(void) { return sInviteIp[0] ? sInviteIp : NULL; }
uint16_t p2p_nat_invite_port(void) { return sInvitePort; }
const char* p2p_nat_ipv6(void) { return sIpv6[0] ? sIpv6 : NULL; }
