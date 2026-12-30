#ifndef P2P_H
#define P2P_H

#include <PR/ultratypes.h>
#include <stdbool.h>
#include "../network.h"

/* P2P-транспорт (NS_P2P): полносеточный UDP с hole-punching'ом.
 * См. docs/p2p_plan.md (§2.3, фаза 2 в §3).
 * Игровой трафик идёт напрямую пир↔пир; хост (NT_SERVER) остаётся
 * control-plane авторитетом. Signaling — через хост как rendezvous:
 * хост узнаёт endpoint пира из source-адреса JOIN_REQUEST/PUNCH.
 *
 * Таблица пиров ведётся транспортом (индекс — localIndex):
 *  - slot 0: у клиента адрес хоста из конфига, у хоста — не используется;
 *  - slot i>0: endpoint, привязанный в save_id() по source-адресу
 *    последнего принятого пакета (хост) либо из signaling'а (фаза 4).
 * Игровые пакеты адресату с punched==false не отправляются (drop) —
 * punch-пакеты (PACKET_P2P_PUNCH/_ACK) идут всегда.
 */

extern struct NetworkSystem gNetworkSystemP2p;

/* --- API для packet_p2p.c (обработчики PUNCH/PUNCH_ACK) --- */

/* Токен для исходящего PUNCH. У хоста всегда свой sessionToken,
 * у пира — выученный из PUNCH_ACK хоста (0, пока не выучил). */
u64 p2p_punch_token(u8 localIndex);
/* Токен для исходящего PUNCH_ACK (авторитетный для получателя). */
u64 p2p_ack_token(u8 localIndex);
/* Сессионный токен: у хоста сгенерированный при initialize,
 * у пира выученный (фаза 4 раздаст его всем пирам в JOIN). */
u64 p2p_session_token(void);

/* Приём PUNCH: проверяет токен по роли, при успехе помечает пира punched.
 * Возвращает true, если на PUNCH надо ответить PUNCH_ACK. */
bool p2p_on_punch_received(u8 localIndex, u64 token);
/* Приём PUNCH_ACK: пир запоминает токен хоста; обе стороны помечают пира punched. */
void p2p_on_punch_ack_received(u8 localIndex, u64 token);

/* --- Доступ к таблице пиров (update(), будущие фазы) --- */

bool p2p_is_punched(u8 localIndex);
/* localIndex по endpoint'у (sockaddr_in6), UNKNOWN_LOCAL_INDEX если неизвестен. */
u8 p2p_local_index_from_endpoint(const void* addr);
/* Явно привязать endpoint к слоту (фаза 4: из NETWORK_PLAYERS/PEER_JOINED). */
void p2p_set_peer_endpoint(u8 localIndex, const void* addr);

#endif
