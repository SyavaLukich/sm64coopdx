#ifndef P2P_H
#define P2P_H

#include <PR/ultratypes.h>
#include <stdbool.h>
#include "../network.h"
#include "natdetect.h"

/* P2P-транспорт (NS_P2P): полносеточный UDP с hole-punching'ом.
 * См. docs/p2p_plan.md (§2.3, фаза 2 в §3).
 * Игровой трафик идёт напрямую пир↔пир; хост (NT_HOST) остаётся
 * control-plane авторитетом. Signaling — через хост как rendezvous:
 * хост узнаёт endpoint пира из source-адреса JOIN_REQUEST/PUNCH.
 *
 * Таблица пиров ведётся транспортом (индекс — NetworkPlayer localIndex):
 *  - slot 0 — локальный игрок (транспорт не использует);
 *  - у клиента endpoint хоста до создания хост-NetworkPlayer'а живёт
 *    отдельно (sHostAddr, из конфига), затем переезжает в слот хоста (1);
 *  - slot i>0: endpoint из save_id() (хост: по source JOIN_REQUEST)
 *    либо из signaling'а хоста (PEER_ENDPOINTS/PEER_JOINED, фаза 4).
 * Игровые пакеты адресату с punched==false не отправляются (drop) —
 * punch-пакеты (PACKET_P2P_PUNCH/_ACK) идут всегда.
 */

extern struct NetworkSystem gNetworkSystemP2p;

/* --- API миграции хоста (фаза 8) --- */

/* Локальный игрок стал хостом (выборы после потери старого хоста):
 * генерирует новый sessionToken, сбрасывает pre-bind состояние хоста
 * (sHostAddr/sHostLocalIndex) и освежает bound-порт/LAN-IP для инвайта. */
void p2p_promote_to_host(void);
/* Пир принял нового хоста: ротирует sessionToken на токен нового хоста
 * и привязывает маршруты к его слоту (endpoint уже в таблице пиров —
 * миграция не меняет endpoint'ы, punch-состояние сохраняется). */
void p2p_accept_new_host(u8 localIndex, u64 token);

/* --- API для packet_p2p.c (обработчики PUNCH/PUNCH_ACK) --- */

/* Токен для исходящего PUNCH. У хоста всегда свой sessionToken,
 * у пира — выученный из PUNCH_ACK хоста (0, пока не выучил). */
u64 p2p_punch_token(u8 localIndex);
/* Токен для исходящего PUNCH_ACK (авторитетный для получателя). */
u64 p2p_ack_token(u8 localIndex);
/* Сессионный токен: у хоста сгенерированный при initialize,
 * у пира выученный из PUNCH_ACK'а и из JOIN (фаза 4). */
u64 p2p_session_token(void);
/* Принять токен из JOIN (только если свой ещё не выучен). */
void p2p_set_session_token(u64 token);

/* Приём PUNCH: проверяет токен по роли, при успехе помечает пира punched.
 * Возвращает true, если на PUNCH надо ответить PUNCH_ACK. */
bool p2p_on_punch_received(u8 localIndex, u64 token);
/* Приём PUNCH_ACK: пир запоминает токен хоста; обе стороны помечают пира punched. */
void p2p_on_punch_ack_received(u8 localIndex, u64 token);

/* --- Доступ к таблице пиров (update(), будущие фазы) --- */

bool p2p_is_punched(u8 localIndex);
/* localIndex по endpoint'у (sockaddr_in6), UNKNOWN_LOCAL_INDEX если неизвестен
 * (в частности, хост у клиента до привязки его слота). */
u8 p2p_local_index_from_endpoint(const void* addr);
/* Явно привязать endpoint к слоту (фаза 4: из NETWORK_PLAYERS/PEER_JOINED). */
void p2p_set_peer_endpoint(u8 localIndex, const void* addr);

/* --- Обнаружение NAT, реле и резерв через хоста (фаза 9) --- */

/* Запустить обнаружение NAT (STUN/UPnP/IPv6), если ещё не запускалось
 * для текущего порта. Вызывается из панели хоста перед предупреждением
 * и из initialize() хоста. */
void p2p_nat_ensure_detected(void);
/* Обнаруженный публичный endpoint для инвайта строкой "IP:port"
 * (IPv6 — в скобках) или NULL, если не обнаружен. Статический буфер. */
const char* p2p_detected_endpoint(void);
/* Активно ли реле (конфиг задан; слот может быть ещё не получен). */
bool p2p_relay_active(void);

#endif
