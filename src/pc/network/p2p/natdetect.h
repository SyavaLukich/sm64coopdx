#ifndef P2P_NATDETECT_H
#define P2P_NATDETECT_H

#include <stdbool.h>
#include <stdint.h>

/* Обнаружение NAT/публичного endpoint'а хоста (фаза 9, упрощение UX):
 *  - UPnP IGD: проброс UDP-порта на домашнем роутере + внешний IP;
 *  - STUN (RFC 5389): mapped-адрес нашего сокета;
 *  - глобальный IPv6 исходящего интерфейса (connect-трюк).
 * Всё — с жёсткими таймаутами, любая неудача = статус UNKNOWN и
 * старое поведение (LAN-IP в инвайте). При CGNAT провайдера (100.64/10
 * или приватный внешний IP) статус честно помечается P2P_NAT_CGNAT:
 * входящие напрямую невозможны, нужны реле/хост у друга (фаза 9). */

enum P2PNatStatus {
    P2P_NAT_UNKNOWN = 0, /* ничего не выяснили (или не запускали) */
    P2P_NAT_PUBLIC,      /* есть публичный IPv4 (конфиг/без NAT) */
    P2P_NAT_IPV6,        /* есть глобальный IPv6 — инвайт по нему */
    P2P_NAT_FORWARDED,   /* UPnP пробросил порт, внешний IP публичный */
    P2P_NAT_MAPPED,      /* за NAT'ом, STUN дал публичный mapped endpoint */
    P2P_NAT_CGNAT,       /* внешний адрес приватный/100.64 — провайдерский NAT */
};

#ifndef P2P_NAT_STANDALONE
#include "socket.h" /* SOCKET, INVALID_SOCKET */
#else
typedef int SOCKET;
#define INVALID_SOCKET (-1)
#endif

/* Полный проход обнаружения для хоста. port — слушающий порт игры,
 * lanIp — локальный IPv4 (может быть ""), mainSock — уже забиндованный
 * игровой сокет (INVALID_SOCKET до initialize — тогда проба идёт
 * отдельным сокетом на lanIp:port). Блокируется не дольше пары секунд.
 * Идемпотентна: повторный вызов с тем же портом — no-op. */
void p2p_nat_detect(uint16_t port, const char* lanIp, SOCKET mainSock, bool allowUpnp);
/* Сброс кэша (shutdown/перехост). */
void p2p_nat_reset(void);
/* Было ли обнаружение для этого порта. */
bool p2p_nat_detected_for_port(uint16_t port);

enum P2PNatStatus p2p_nat_status(void);
/* Выбранный для инвайта IP (строка; IPv6 — без скобок) или NULL. */
const char* p2p_nat_invite_ip(void);
/* Выбранный для инвайта порт (mapped-порт при MAPPED, иначе 0 = слушающий). */
uint16_t p2p_nat_invite_port(void);
/* Глобальный IPv6 (строка) или NULL. */
const char* p2p_nat_ipv6(void);

/* --- Доступно тестам (standalone) --- */

/* Парсинг STUN Binding Response: XOR-MAPPED-ADDRESS (0x0020) или
 * MAPPED-ADDRESS (0x0001). txnId должен совпасть. ipOut/portOut — результат. */
bool p2p_nat_parse_stun_response(const uint8_t* data, uint16_t length,
                                 const uint8_t txnId[12],
                                 char* ipOut, uint16_t ipOutSize, uint16_t* portOut);
/* Извлечь тело из сырого HTTP-ответа (учитывает chunked). Возвращает длину тела или -1. */
int p2p_nat_http_extract_body(const char* response, int respLen, char* bodyOut, int bodyCap);
/* Найти в UPnP device XML controlURL сервиса WANIPConnection/WANPPPConnection.
 * controlUrlOut может быть относительным (начинается с '/'). */
bool p2p_nat_parse_upnp_device(const char* xml, char* controlUrlOut, uint16_t outSize);
/* Значение первого XML-тега <tag>...</tag> в буфере. */
bool p2p_nat_xml_value(const char* xml, const char* tag, char* out, uint16_t outSize);

#endif
