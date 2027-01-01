# План переноса мультиплеера sm64coopdx на P2P (full mesh + host authority + собственный hole-punching)

> Статус: **план, код не изменён**. Основание: анализ ветки `arena/3df44688-sm64coopdx` (база `8cd6e59`).
> Выбранная модель (по ответам): **полный mesh** (каждый пир шлёт пакеты напрямую всем остальным, выделенного сервера нет), **хост остаётся авторитетом** для control-plane (назначение `globalIndex`, сейв, кик/бан, моды, `ServerSettings`), **собственный UDP hole-punching** вместо CoopNet, **Socket-транспорт удаляется**, проверка — **CBMC + gcc** (`-fanalyzer`, ASan/UBSan).
> Принцип: **не трогать код, не относящийся к мультиплееру** (`src/game/*` за пределами `NT_NONE`-проверок, аудио, графика, Lua API за пределами `network_is_server`, моды и т.д.).

---

## 1. Что есть сейчас (результат анализа)

### 1.1. Слои сети

| Слой | Файлы | Роль |
|---|---|---|
| Абстракция транспорта | `src/pc/network/network.h` (`struct NetworkSystem`), `network.c` (`network_set_system`, `network_init`, `network_send_to`, `network_send`, `network_receive`, `network_update`, `network_shutdown`) | Единая точка входа для всех пакетов. `gNetworkSystem` — указатель на активный транспорт, `gNetworkType` — `NT_NONE/NT_SERVER/NT_CLIENT` (`src/pc/cliopts.h`). |
| Транспорт Socket | `src/pc/network/socket/socket.c` (+ `socket_linux.c`, `socket_windows.c`) | Прямой UDP на `IP:порт` к выделенному серверу. Сервер `bind` на `configHostPort`, клиент `resolve_domain(configJoinIp)` + `sendto`. `requireServerBroadcast = true` — клиент шлёт всё через сервер, сервер ретранслирует. |
| Транспорт CoopNet | `src/pc/network/coopnet/coopnet.c`, `coopnet_id.c`, `lib/coopnet/include/libcoopnet.h` (бинарники `libcoopnet.a` + `libjuice.a` = ICE) | P2P-транспорт уже есть, но **хост всё равно работает как `NT_SERVER`**: лобби/создание/джойн через CoopNet-сервер, игровой трафик — напрямую между пирами (`coopnet_send_to`). `requireServerBroadcast = false`. |
| Пакеты | `src/pc/network/packets/packet.h`, `packet.c`, `packet_read_write.c`, `packet_reliable.c`, `packet_ordered.c`, `packet_*.c` (46 файлов, ~6350 строк) | Формат пакета, сжатие zlib (`packet_compress`/`packet_decompress`), хэш (`packet_hash`/`packet_check_hash`), reliable (seqId + ACK + resend), ordered (groupId + seqId), фильтрация по уровню/зоне (`levelAreaMustMatch`/`levelMustMatch`). |
| Игроки | `src/pc/network/network_player.h/.c`, `network_utils.h/.c` | `gNetworkPlayers[MAX_PLAYERS=16]` (`include/types.h:602`), `localIndex` (0 = локальный игрок, индекс в `gMarioStates[]`) vs `globalIndex` (идентификатор в сессии). `gNetworkPlayerLocal`, `gNetworkPlayerServer`. |
| Синхронизация объектов | `src/pc/network/sync_object.h/.c`, `packets/packet_object.c`, `packet_player.c` | Владение объектом — ближайший игрок (`sync_object_should_own`: дистанция + `heldByObj` + override). `syncId` блоки по 4096 на игрока (`sync_object_get_available_local_id`: `(globalIndex+1)*4096`). |
| UI/конфиг/CLI | `src/pc/djui/djui_panel_host*.c`, `djui_panel_join*.c`, `djui_lobby_entry.c`, `src/pc/configfile.h/.c`, `src/pc/cliopts.h/.c`, `src/pc/pc_main.c`, `Makefile` (`COOPNET ?= 1`, линковка `lib/coopnet/*`) | Выбор транспорта (`configNetworkSystem` = `NS_SOCKET/NS_COOPNET`), хост/джойн, лобби-браузер CoopNet, `--server/--client/--coopnet` флаги. |

### 1.2. Ключевые инварианты текущей клиент-серверной модели

1. **Сервер — арбитр и релей (Socket-режим).** `packet.c:packet_receive`: если `NT_SERVER` и `destGlobalId != BROADCAST`, пакет форвардится получателю; если `requestBroadcast && requireServerBroadcast`, сервер рассылает всем. `network.c:network_send_to` (строки 319–320) и `network_send` (384–385): клиент с `requireServerBroadcast` всегда шлёт через `gNetworkPlayerServer->localIndex`.
2. **`gNetworkPlayerServer` — отдельный слот.** На клиенте `localIndex 1` всегда сервер (`network_player_connected`: `type == NPT_SERVER → localIndex = 1`; `network_utils.c`: `localIndex 1 → globalIndex 0`). На сервере `local == global`, `gNetworkPlayerServer == gNetworkPlayerLocal` (хост).
3. **Join — только через сервер.** `packet_join.c`: клиент шлёт `PACKET_JOIN_REQUEST` серверу → сервер назначает свободный `globalIndex` (`network_send_join`), шлёт `PACKET_JOIN` (версия, `ServerSettings`, EEPROM 512 байт) + `PACKET_NETWORK_PLAYERS` (список всех игроков + `networkId` для транспорта). Клиент проверяет версию, создаёт `NPT_SERVER` + `NPT_LOCAL`, запрашивает моды (`MOD_LIST_REQUEST`) и Lua sync table.
4. **Level/area sync — через сервер.** `packet_change_level.c` / `packet_change_area.c`: клиент шлёт `CHANGE_LEVEL/CHANGE_AREA` серверу; сервер (`player_changed_level`/`player_changed_area`) ищет пира в том же уровне/зоне (`get_network_player_from_level/area`) и шлёт ему `LEVEL_REQUEST/LEVEL_AREA_REQUEST/AREA_REQUEST`. Ответ — `LEVEL`/`AREA`/`SYNC_VALID` напрямую от пира-источника, но **инициация — серверная**. `packet_sync_valid.c`: `informServer` — клиент информирует сервер о валидности.
5. **Сейв/моды/кик — серверные.** `packet_save_file.c` (`SAVE_FILE` → сервер делает `save_file_do_save`), `packet_mod_list.c` / `packet_download.c` (сервер — источник модов, клиент проверяет `p->localIndex == gNetworkPlayerServer->localIndex`), `packet_kick.c` (только сервер кикает, клиент отказывает не-серверным кикам), `packet_leaving.c` (клиент отказывает не-серверным `LEAVING`), `packet_network_players.c` (только сервер шлёт список).
6. **Ping/keepalive/timeout — серверные.** `network_player.c:network_player_update`: сервер пингует всех клиентов и дропает после `NETWORK_PLAYER_TIMEOUT (15с)`; клиент пингует только сервер и дропает сессию, если сервер молчит `15с*1.5`. `packet_ping.c`, `packet_keep_alive.c`.
7. **Адреса транспорта.** Socket: `sAddr[MAX_PLAYERS]` (`sockaddr_in6`), `save_id` копирует адрес сервера (`sAddr[0]`). CoopNet: `sNetworkUserIds[MAX_PLAYERS]` (`u64 userId`), `destId` для отображения. `get_id_str` используется для бан-листа (`ban_list.c`) и модераторов (`moderator_list.c`) — **IP-строка для Socket, destId для CoopNet**.
8. **Reliable/ordered — попарные, но с серверным релеем.** `packet_reliable.c`: список `PacketLinkedList`, ACK (`PACKET_ACK`), resend с backoff (`RELIABLE_RESEND_RATE 0.07`, `MAX_RESEND_ATTEMPTS 15`). `packet_ordered.c`: таблица по `(fromGlobalId, groupId)`, `processSeqId`. В Socket-режиме ACK идёт через сервер, в CoopNet — напрямую.

### 1.3. Что уже P2P-совместимо (хорошая новость)

- `network_send` (broadcast) уже итерирует всех подключённых пиров и фильтрует по `levelAreaMustMatch`/`levelMustMatch` — в mesh это почти готово, нужно только убрать редирект на сервер.
- `sync_object_should_own` уже децентрализован (дистанция по `gMarioStates[]`, без сервера) — в mesh каждый пир видит всех игроков локально, логика не меняется.
- `PACKET_PLAYER` / `PACKET_OBJECT` уже содержат `globalIndex` отправителя и проверяются через `packet_spoofed` — в mesh это работает без сервера.
- CoopNet-режим уже доказывает, что `requireServerBroadcast = false` + прямой `send_to` работает с существующим `packet.c` (кроме серверного релей-ветвления, которое в CoopNet просто не срабатывает, т.к. `requireServerBroadcast == false`).

---

## 2. Целевая архитектура (P2P)

### 2.1. Топология: mesh data-plane + host control-plane

```
        ┌──────────── Host (globalIndex 0, NT_SERVER) ────────────┐
        │  control-plane: join/globalIndex, save, mods, kick/ban,  │
        │  ServerSettings, signaling (обмен endpoint'ами)         │
        └──────┬───────────────┬───────────────┬──────────────────┘
               │ ICE-like UDP  │               │
        ┌──────▼─────┐  ┌──────▼─────┐  ┌──────▼─────┐
        │ Peer 1     │◄─┤ Peer 2     │◄─┤ Peer 3     │  data-plane:
        │ (global 1) │  │ (global 2) │  │ (global 3) │  PACKET_PLAYER,
        └────────────┘  └────────────┘  └────────────┘  PACKET_OBJECT,
                                                          LEVEL/AREA, CHAT...
                                                          — напрямую пир→пир
```

- **Data-plane — полный mesh.** Каждый пир хранит `endpoint` каждого другого пира и шлёт пакеты напрямую (`network_send_to(localIndex)` → `sendto(endpoint)`). Серверного релея нет.
- **Control-plane — хост.** Хост назначает `globalIndex`, хранит канонический сейв, раздаёт моды, кикает/банит, рассылает `ServerSettings` и список пиров. Это сохраняет ~80% существующей логики (`packet_join`, `packet_save_*`, `packet_mod_list`, `packet_kick`) без переписывания в полностью децентрализованную модель.
- **Signaling — хост как rendezvous.** Без CoopNet-сервера и без DHT: хост делится своим публичным endpoint'ом out-of-band (копипаст `IP:порт` / invite-код), джойнер пробивает NAT к хосту, хост узнаёт endpoint джойнера из source-адреса `JOIN_REQUEST`, затем хост рассылает всем endpoint'ы (новый `PACKET_PEER_ENDPOINTS` или расширенный `NETWORK_PLAYERS`) и каждый пир пробивает NAT напрямую к каждому. После этого хост для игрового трафика не нужен (кроме control-plane).

### 2.2. Роли и индексы (минимальный дифф)

- Сохранить имена `NT_SERVER` (= хост) / `NT_CLIENT` (= пир) на время миграции, чтобы не переписывать 67+20 проверок `gNetworkType == NT_SERVER/NT_CLIENT` по репозиторию. Семантика меняется: `NT_SERVER` больше не «выделенный сервер», а «хост-пир с `globalIndex 0`». В финальной чистке переименовать в `NT_HOST/NT_PEER` (отдельный шаг, после стабилизации).
- Сохранить правило `localIndex 0 = self`, `localIndex 1 = host (global 0)` для пиров. Это уже совпадает с текущей клиентской логикой (`network_player_connected`, `network_utils.c`) — меняется только трактовка: `1` — не «сервер», а «хост-пир». Для хоста `local == global` (как сейчас).
- `gNetworkPlayerServer` переименовать в `gNetworkPlayerHost` (или оставить имя как алиас на переходный период). `NPT_SERVER` → `NPT_HOST`. `PACKET_DESTINATION_SERVER` → `PACKET_DESTINATION_HOST`.
- `gNetworkServerAddr` удалить (проверка «пакет от неизвестного сервера» в `packet.c:164` заменяется проверкой «пакет от неизвестного пира»: `localIndex` известен и endpoint совпадает с таблицей пиров).
- `requireServerBroadcast` удалить из `struct NetworkSystem` (всегда `false` в mesh). Ветвления в `network.c`/`packet.c`, зависящие от него, удалить.

### 2.3. Транспорт: новый `NS_P2P` (замена `NS_SOCKET` + `NS_COOPNET`)

Новый файл `src/pc/network/p2p/p2p.c` (+ `p2p.h`), регистрируется как `gNetworkSystemP2p` с `requireServerBroadcast = false` (поле будет удалено, см. выше).

- **Один UDP-сокет** на пир, non-blocking (`recvfrom` в цикле в `update()`, как сейчас `ns_socket_update`). IPv6-сокет с IPv4-mapped адресами (переиспользовать подход `resolve_domain` из `socket.c`), поддержка IPv4 и IPv6.
- **Таблица пиров:** `struct P2pPeer { struct sockaddr_in6 endpoint; bool punched; u32 lastSeen; u64 sessionToken; } sPeers[MAX_PLAYERS];` Индекс = `localIndex`. `save_id`/`clear_id`/`dup_addr`/`match_addr`/`get_id_str` переписываются под endpoint (для бан-листа — см. §5).
- **Hole-punching (simultaneous open):**
  1. Хост `bind` на `configP2pPort` (по умолчанию 7777, как `DEFAULT_PORT`), показывает свой публичный endpoint (узнаётся из первого входящего пакета или из STUN-like запроса к хосту — см. ниже).
  2. Джойнер шлёт `JOIN_REQUEST` на endpoint хоста + одновременно punch-пакеты (`PACKET_P2P_PUNCH` с `sessionToken`) каждые 100 мс, пока не получит `PUNCH_ACK` / `JOIN`.
  3. Хост, получив `JOIN_REQUEST`, записывает source-endpoint джойнера в `sPeers[localIndex]`, отвечает `JOIN` + `NETWORK_PLAYERS` (с endpoint'ами всех пиров).
  4. Джойнер пробивает NAT к каждому пиру из списка (punch-пакеты до `PUNCH_ACK`), каждый пир пробивает NAT к джойнеру (узнав его endpoint из хост-броадкаста `PACKET_PEER_JOINED`).
  5. После `punched == true` пир шлёт игровые пакеты напрямую. Если punch не удался за таймаут (симметричный NAT с обеих сторон) — понятная ошибка в UI («NAT traversal failed, нужен port forwarding / IPv6»), без молчаливого зависания.
- **STUN-like discovery без внешнего сервера:** публичный endpoint пира = source-адрес, который видит хост. Для хоста, который сам за NAT, нужен внешний ориентир: MVP — хост показывает `IP:порт` из конфига/ручного ввода (пользователь вводит свой публичный IP:порт, как сейчас в Socket-режиме) + авто-детект через первый `JOIN_REQUEST` (хост видит, откуда пришёл джойнер). Полноценный STUN (свой echo-сервер) — опциональный шаг 2.1, не блокер для MVP. Явно задокументировать: **symmetric NAT ↔ symmetric NAT без реле не пробивается** (ограничение классического hole-punching, не баг).
- **Безопасность:** `sessionToken` (случайный `u64` на сессию, генерируется хостом, раздаётся в `JOIN`) включается в punch-пакеты и проверяется при приёме (защита от случайных пакетов и простых spoof'ов). Полноценное шифрование/аутентификация — вне MVP (текущий `packet_hash` — XOR, не криптография; см. риски).

### 2.4. Пакеты: что меняется, что нет

**Не меняются (только маршрутизация):** `PACKET_PLAYER`, `PACKET_OBJECT`, `PACKET_SPAWN_*`, `PACKET_COLLECT_*`, `PACKET_CHAT`, `PACKET_DEATH`, `PACKET_PING/PONG`, `PACKET_KEEP_ALIVE`, `PACKET_DEBUG_SYNC`, `PACKET_PLAYER_SETTINGS`, `PACKET_CHANGE_WATER_LEVEL`, `PACKET_GLOBAL_POPUP`, `PACKET_LUA_CUSTOM*`, `PACKET_CUSTOM`, `PACKET_ACK`, `PACKET_LEVEL_SPAWN_INFO`, `PACKET_LEVEL_MACRO`, `PACKET_LEVEL_RESPAWN_INFO`, `PACKET_AREA`, `PACKET_LEVEL` (формат и обработка те же, меняется только кто кого просит).

**Меняются (control-plane / signaling):**
- `PACKET_JOIN_REQUEST` / `PACKET_JOIN` — напрямую джойнер→хост (уже так в CoopNet, в Socket — через `sAddr[0]`; в P2P — через endpoint хоста). `JOIN` дополняется `sessionToken` + endpoint'ами пиров.
- `PACKET_NETWORK_PLAYERS` / `PACKET_NETWORK_PLAYERS_REQUEST` — хост→джойнер напрямую; дополняется endpoint'ами. Запрос — напрямую хосту.
- **Новые:** `PACKET_P2P_PUNCH` (punch + ACK, не сжимается? или сжимается как обычный — решить на шаге 2), `PACKET_PEER_JOINED` (хост→все: новый пир + его endpoint), `PACKET_PEER_LEFT` (любой пир→все, замена серверному `LEAVING`-броадкасту).
- `PACKET_CHANGE_LEVEL` / `PACKET_CHANGE_AREA` — больше не «клиент→сервер», а **локальный выбор пира-источника**: отправитель сам вызывает `get_network_player_from_level/area` и шлёт `LEVEL_REQUEST` напрямую. Серверная медиация (`player_changed_level` на сервере) удаляется; хост делает то же локально для себя.
- `PACKET_SYNC_VALID` — убрать `informServer` (нет сервера для информирования). `fromGlobalIndex` проверка «только от сервера» (`packet_sync_valid.c:78`) убрать.
- `PACKET_LEAVING` — принимать от любого пира (убрать проверку `type != NPT_SERVER` в `packet_leaving.c:32`). Отправитель шлёт всем (`network_send`), а не только хосту.
- `PACKET_KICK` — хост→цель напрямую (как сейчас) + хост→все `PEER_LEFT` (чтобы остальные пиры тоже дропнули кикнутого). Клиентская проверка «кик только от сервера» (`packet_kick.c`) меняется на «кик только от хоста».
- `PACKET_SAVE_FILE` / `SAVE_SET_FLAG` / `SAVE_REMOVE_FLAG` — пир→хост напрямую (замена `gNetworkPlayerServer` на хоста). Хост применяет к своему сейву (как сейчас).
- `PACKET_MOD_LIST*` / `PACKET_DOWNLOAD*` — джойнер→хост напрямую (как в CoopNet). Проверки `p->localIndex == host` остаются, но с новым смыслом.
- `PACKET_LUA_SYNC_TABLE*` — аналогично, напрямую хосту.

### 2.5. UI / конфиг / CLI

- **Удалить:** CoopNet лобби-браузер (`djui_panel_join_lobbies.c`, `djui_lobby_entry.c`, `djui_panel_join_private.c` частично), CoopNet пароль в хост-панели, `configCoopNetIp/Port`, `configPassword`, `configDestId`, `configNetworkSystem` выбор, `lib/coopnet/*`, `COOPNET` из `Makefile`.
- **Оставить/переработать:** `djui_panel_host.c` (хост: порт + показ публичного endpoint'а + invite-код), `djui_panel_join_direct.c` (джойн по `IP:порт` хоста — уже есть парсер, переиспользовать), `djui_panel_host_message.c` (предупреждение про NAT/port forwarding вместо предупреждения про Socket).
- **Конфиг:** `configHostPort` → `configP2pPort` (или оставить имя), `configJoinIp/Port` — endpoint хоста. Добавить `configP2pPublicIp` (ручной публичный IP для хоста за NAT), `configP2pSessionToken` (не сохранять, генерировать). `configNetworkSystem` удалить (только P2P).
- **CLI:** `--server/--client/--coopnet` → `--p2p-host [PORT]` / `--p2p-join IP [PORT]` (+ `--p2p-public-ip IP` для хоста). `--headless` удалить (выделенного headless-сервера больше нет; хост — обычный пир с рендером). `pc_main.c` ветвления переписать.
- **Discord invites:** `discord_activity.c` использует `get_lobby_id`/`get_lobby_secret` (`coopnet:ID:password`). В P2P invite = `IP:порт` хоста (или `p2p:IP:PORT`). Обновить `discord_activity_update` и `NetworkSystem::get_lobby_id/secret` (или удалить из интерфейса, заменить на `get_invite_code`).

---

## 3. Пошаговый план (каждый шаг — с проверкой CBMC + gcc)

> Общее правило: каждый шаг компилируется с `-Wall -Wextra -Werror -fanalyzer`, проходит ASan/UBSan harness, а где есть инварианты — CBMC. Шаг считается готовым, когда его критерии выполнены; следующий шаг не начинается, пока предыдущий не зелёный. Коммиты — по шагам, только мультиплеерные файлы.

### Фаза 0. База и harness'ы (без изменения логики)

**Цель:** воспроизводимая сборка + тестовые harness'ы для пакетного кода, чтобы все следующие фазы проверялись автоматически.

1. Зафиксировать базовую сборку: `make -j` (Linux, `COOPNET=1` и `COOPNET=0` оба собираются), записать хэш бинаря. Убедиться, что `gcc 12.2` доступен, `clang/CBMC/SeaHorn` отсутствуют (проверено: `which clang cbmc` — пусто).
2. Создать `tests/p2p/` (новая директория, не трогает игру):
   - `harness_packet_rw.c` — `packet_init` → `packet_write` → `packet_initial_read` → `packet_read` round-trip для всех типов полей, включая границы `PACKET_LENGTH (3000)`.
   - `harness_reliable.c` — `network_remember_reliable` / `network_receive_ack` / `network_update_reliable` с фейковым `clock_elapsed`, проверка resend и `MAX_RESEND_ATTEMPTS`.
   - `harness_ordered.c` — `packet_ordered_add` / `packet_ordered_update` с перестановками и потерями.
   - `harness_mapping.c` — `network_global_index_from_local` / `network_local_index_from_global` для всех `globalIndex 0..15` × `selfGlobal 0..15`, проверка биективности.
   - `harness_sync_id.c` — `sync_object_set_id` / `sync_object_get_available_local_id` блоки по 4096.
   - Каждый harness собирается с `-fsanitize=address,undefined -g` и гоняется в CI-скрипте `tests/p2p/run.sh`.
3. CBMC: скачать готовый бинарник CBMC с GitHub releases (разрешённый хост `github.com`), положить в `tests/p2p/cbmc/` (не коммитить бинарь, только скрипт скачивания). Написать `cbmc_packet_rw.c` с `__CPROVER_assert` на границы буфера, `cbmc_mapping.c` на биективность маппинга, `cbmc_reliable.c` на отсутствие утечек/дабл-фри в `remove_node_from_list`.
4. gcc `-fanalyzer`: прогнать на `src/pc/network/**`, зафиксировать базовые предупреждения (ожидаются существующие — не чинить в этой фазе, только зафиксировать как baseline).

**Проверка:** `tests/p2p/run.sh` зелёный на чистом дереве; `cbmc --version` работает; `-fanalyzer` baseline записан.
**Файлы:** только `tests/p2p/*` (новые). Код игры не трогается.

### Фаза 1. Убрать серверный релей (подготовка к mesh, транспорты ещё старые)

**Цель:** `network_send`/`packet_receive` работают как mesh даже на старых транспортах, чтобы фаза 2 не меняла логику, а только транспорт.

1. `network.h`: пометить `requireServerBroadcast` как deprecated (оставить поле, но игнорировать), `gNetworkServerAddr` — deprecated.
2. `network.c:network_send_to` (319–320) и `network_send` (384–385): убрать редирект `localIndex = gNetworkPlayerServer->localIndex`. `network_send` (broadcast) уже итерирует всех пиров — оставить как есть, убедиться, что фильтрация по `levelAreaMustMatch` работает для клиента (сейчас клиентский `network_send` фильтрует, серверный `network_send_to` фильтрует — унифицировать).
3. `packet.c:packet_receive` (206, 224): убрать серверный форвард (`destGlobalId != BROADCAST → network_send_to(dest)`) и серверный броадкаст (`requestBroadcast && requireServerBroadcast`). В mesh каждый пакет адресован напрямую; `destGlobalId` остаётся как hint для `packet_spoofed`, но не для ретрансляции.
4. `packet.c:164` (`gNetworkServerAddr` проверка): заменить на проверку «пакет от неизвестного пира» (см. фазу 3, пока — заглушка, пропускающая как сейчас, с `LOG_INFO`).
5. `network.c:network_send_to` (260): `PACKET_DESTINATION_SERVER` → `PACKET_DESTINATION_HOST` (переименовать константу, значение `-2` сохранить для совместимости формата пакета).

**Проверка:** harness'ы фазы 0 зелёные; ручной тест: Socket-режим с 2 клиентами — пакеты `PLAYER`/`OBJECT`/`CHAT` доходят напрямую (в логах нет «sending to myself»); CBMC на `packet_receive` — нет новых assert'ов; `-fanalyzer` без новых предупреждений.
**Файлы:** `network.h`, `network.c`, `packets/packet.h`, `packets/packet.c`. Не трогать `socket.c`, `coopnet.c` (кроме переименования константы, если нужна).

### Фаза 2. Новый транспорт `NS_P2P` (UDP + hole-punching, сосуществует со старыми)

**Цель:** новый `NetworkSystem` рядом со старыми, выбирается флагом/конфигом, старые ещё не удалены.

1. Создать `src/pc/network/p2p/p2p.c` + `p2p.h`:
   - `ns_p2p_initialize(NT_SERVER/NT_CLIENT, reconnecting)`: создать UDP-сокет (`socket_initialize` из `socket_linux/windows`), `bind` на `configHostPort` (хост) или ephemeral (пир), таблица `sPeers`.
   - `ns_p2p_update()`: цикл `recvfrom`, `localIndex` по совпадению endpoint'а с таблицей (как `socket_receive`), `network_receive(localIndex, &endpoint, data, len)`. Неизвестный endpoint → `UNKNOWN_LOCAL_INDEX` (для `JOIN_REQUEST`/`PUNCH`).
   - `ns_p2p_send(localIndex, addr, data, len)`: `sendto(sPeers[localIndex].endpoint)`. Если `punched == false` — всё равно слать (punch-пакеты и есть обычные пакеты с особым типом).
   - `save_id/clear_id/dup_addr/match_addr/get_id_str`: endpoint-таблица. `get_id_str` — `IP:порт` строка (для логов; для бан-листа см. фазу 5).
   - `get_lobby_id/secret`: `p2p:IP:PORT` (invite-код).
   - `shutdown`: закрыть сокет, очистить таблицу.
2. Punch-протокол (минимальный, без внешнего STUN):
   - Новые типы пакетов в `packet.h`: `PACKET_P2P_PUNCH` (с `sessionToken`), `PACKET_P2P_PUNCH_ACK`. Формат: `sessionToken (u64) + globalIndex (u8) + endpointString (для signaling)`.
   - Хост: на `JOIN_REQUEST`/`PUNCH` от неизвестного endpoint'а — записать endpoint, ответить `PUNCH_ACK` + `JOIN` (фаза 4 добавит endpoint'ы всех пиров).
   - Пир: слать `PUNCH` хосту каждые 100 мс до `PUNCH_ACK`, затем к каждому пиру из списка.
   - Таймаут punch (5с) → `djui_popup` «NAT traversal failed» + `network_shutdown`.
3. Регистрация: `network.h` — `NS_P2P` в `enum NetworkSystemType`, `network.c:network_set_system` — ветка `NS_P2P → &gNetworkSystemP2p`. `Makefile`: `SRC_DIRS += src/pc/network/p2p` (временно, старые транспорты ещё в сборке).
4. Конфиг: `configP2pPort` (алиас `configHostPort`), `configP2pPublicIp` (новый, пустой = авто). `cliopts`: `--p2p-host/--p2p-join` (новые, старые ещё работают).

**Проверка:** два процесса на localhost (хост + пир, разные порты) — punch проходит (оба видят друг друга как `punched`), `JOIN_REQUEST`/`JOIN`/`NETWORK_PLAYERS` проходят; harness'ы фазы 0 зелёные; CBMC на `p2p` таблицу (индексы `0..MAX_PLAYERS`, нет OOB); `-fanalyzer` чист. Тест на symmetric NAT не требуется в песочнице (нет внешнего NAT) — только localhost + два контейнера с разными NAT (опционально, вручную).
**Файлы:** новые `p2p/*`, `network.h`, `network.c`, `packet.h`, `configfile.h/.c`, `cliopts.h/.c`, `Makefile`. Не удалять `socket/*`, `coopnet/*` в этой фазе.

### Фаза 3. Mesh-маршрутизация (убрать «сервер как единственный собеседник»)

**Цель:** каждый пир общается с каждым напрямую; хост — просто пир с `globalIndex 0` + control-plane.

1. `network_player.c:network_player_update`: заменить серверный ping/timeout на mesh: каждый пир пингует всех (`network_send_ping(np)` для всех `i=1..MAX_PLAYERS`), дропает молчащих после `NETWORK_PLAYER_TIMEOUT` (`network_player_disconnected(globalIndex)` + `network_send(LEAVING)` всем). Убрать ветку `NT_CLIENT && gNetworkSentJoin` (проверка только сервера).
2. `packet_leaving.c`: убрать проверку `type != NPT_SERVER` (32), `network_send_leaving` — `network_send` всем (не только хосту). `network_receive_leaving` — принимать от любого пира.
3. `packet_kick.c`: проверка «только от сервера» → «только от хоста» (`p->localIndex == hostLocalIndex`). Хост после кика шлёт `PEER_LEFT` всем (фаза 4).
4. `packet_network_players.c`: `network_receive_network_players` — убрать проверку «только от сервера» (81), заменить на «только от хоста». `network_send_network_players_request` — напрямую хосту.
5. `packet_sync_valid.c`: убрать `informServer` и проверку `fromGlobalIndex != server` (78). `network_send_sync_valid` — напрямую целевому пиру.
6. `packet.c:164` (`gNetworkServerAddr`): заменить на проверку «endpoint совпадает с таблицей пиров» (`match_addr(sPeers[localIndex].endpoint, p->addr)`). Неизвестный пир + не-`allow_unknown_local_index` → дроп (как сейчас для сервера).
7. `packet_spoofed` (`packet.c:242`): убрать ранний `return false` при `requireServerBroadcast` (поле удаляется) — всегда проверять `globalIndex` vs `localIndex`.
8. `network_utils.c`: `network_global_index_from_local` / `network_local_index_from_global` — переписать под mesh (хост = global 0, self = local 0, остальные — сдвиг как сейчас, но без «серверного» спецкейса). `network_is_server` — оставить имя, смысл «я хост».

**Проверка:** harness `mapping` зелёный для всех комбинаций; 3 процесса (хост + 2 пира) на localhost: `PLAYER`/`OBJECT`/`CHAT` идут пир↔пир без участия хоста (проверить логами: хост не ретранслирует); килл одного пира — остальные дропают его по таймауту и получают `LEAVING`; CBMC на маппинг (биективность) и на `packet_spoofed`.
**Файлы:** `network_player.c`, `network_utils.c`, `packets/packet.c`, `packet_leaving.c`, `packet_kick.c`, `packet_network_players.c`, `packet_sync_valid.c`, `network.c` (удаление `gNetworkServerAddr`).

### Фаза 4. Join и level sync без серверной медиации

**Цель:** джойнер узнаёт всех пиров и пробивает NAT напрямую; level/area запросы идут пир→пир без хоста.

1. `packet_join.c`:
   - `network_send_join_request` — напрямую хосту (endpoint из конфига). Добавить `sessionToken` (генерируется джойнером, хост проверяет/передаёт дальше) — или хост генерирует и шлёт в `JOIN` (решить: хост генерирует, проще).
   - `network_send_join` (хост) — добавить в `JOIN`: `sessionToken`, endpoint'ы всех пиров (или отдельный `PEER_ENDPOINTS` пакет сразу после `JOIN`). `network_send_network_players` — хост→джойнер напрямую (как сейчас, но с endpoint'ами).
   - `network_receive_join` (джойнер) — после создания `NPT_HOST` + `NPT_LOCAL`, сразу punch к каждому пиру из списка (фаза 2), затем `network_send_network_players_request` хосту (если список неполный).
   - Хост после `JOIN` — `network_send(PEER_JOINED)` всем (новый пакет: `globalIndex + endpoint + name/model/palette` нового пира). Остальные пиры создают `NetworkPlayer` + punch к новому.
2. `packet_change_level.c` / `packet_change_area.c`:
   - Удалить `SOFT_ASSERT(NT_SERVER)` в `receive`, удалить серверную `player_changed_level/area` медиацию.
   - `network_send_change_level/area` — локально: обновить свой `NetworkPlayer`, найти `npAny` (`get_network_player_from_level/area`), если нет — `network_send_sync_valid(self)` локально, если есть — `network_send_level_request/level_area_request/area_request` напрямую ему. Хост делает то же для себя (без спецкейса «я сервер»).
   - `network_receive_change_level/area` — больше не нужны как серверные обработчики; заменить на локальный `player_changed_level/area` (тот же код, но вызывается из `send`, а не из `receive`). Старые пакеты `CHANGE_LEVEL/CHANGE_AREA` можно удалить из `packet.h` или оставить как no-op для совместимости (решить: удалить, т.к. старые клиенты не совместимы всё равно).
3. `packet_level_request.c` / `packet_level_area_request.c` / `packet_area_request.c`: убрать спецкейс `NT_SERVER && toNp == local` (прямая отправка `LEVEL`/`AREA` без пакета) — в mesh все запросы идут пакетами напрямую, хост отвечает так же, как пир.
4. `packet_level_respawn_info.c`, `packet_lua_sync_table.c`, `packet_download.c`, `packet_mod_list.c`, `packet_save_file.c`, `packet_command_mod.c`: заменить все `gNetworkPlayerServer->localIndex` на `hostLocalIndex` (хост = `network_player_from_global_index(0)` или `gNetworkPlayerHost`). Убрать проверки `p->localIndex == server` → `== host`.
5. `packet_reliable.c:170` (`JOIN_REQUEST` resend через сервер): заменить на resend напрямую хосту (endpoint из таблицы).

**Проверка:** 3 процесса: джойнер пробивает NAT к обоим пирам без рестарта; смена уровня джойнером запрашивает `LEVEL` напрямую у пира в том же уровне (хост в логах не участвует); harness'ы зелёные; CBMC на `player_changed_level` (нет OOB при `npAny == NULL`).
**Файлы:** `packet_join.c`, `packet_change_level.c`, `packet_change_area.c`, `packet_level_request.c`, `packet_level_area_request.c`, `packet_area_request.c`, `packet_sync_valid.c`, `packet_network_players.c`, `packet_level_respawn_info.c`, `packet_lua_sync_table.c`, `packet_download.c`, `packet_mod_list.c`, `packet_save_file.c`, `packet_command_mod.c`, `packet_reliable.c`, `packet.h` (новые типы).

### Фаза 5. Авторитет хоста (сейв, моды, кик/бан, настройки)

**Цель:** зафиксировать, что хост — единственный авторитет для control-plane, и починить то, что ломается без сервера.

1. **Сейв:** `SAVE_FILE/SET_FLAG/REMOVE_FLAG` — пир→хост напрямую (уже в фазе 4). Хост применяет к своему сейву (`save_file_do_save`, `save_file_set_flag` — без изменений, только маршрутизация). Джойнер при `JOIN` получает EEPROM от хоста (как сейчас) — оставить. Документировать: сейв не реплицируется между пирами, при миграции хоста сейв теряется (см. риски).
2. **Моды:** `MOD_LIST_REQUEST` → хост, `MOD_LIST/DOWNLOAD` — хост→джойнер напрямую (как в CoopNet). Убрать проверки «только от сервера» → «только от хоста». `network_allow_mod_dev_mode` (`network.c`): сейчас `gNetworkSystem == &gNetworkSystemSocket && NT_SERVER` — заменить на `NS_P2P && isHost`.
3. **Кик/бан:** `KICK` — хост→цель + хост→все `PEER_LEFT`. Бан-лист (`ban_list.c`): сейчас по `get_id_str` (IP). В P2P IP динамический/NAT — бан по IP ненадёжен. Заменить ключ на `Discord ID` (`np->discordId`, уже есть в `NETWORK_PLAYERS`) + `globalIndex` на сессию. `moderator_list.c` — аналогично. `packet.c:155` (проверка бана на сервере) → проверка на хосте при `JOIN_REQUEST` (по Discord ID).
4. **Настройки:** `ServerSettings` — хост шлёт в `JOIN` (как сейчас), пиры применяют локально. `network_is_moderator` — без изменений (по `gNetworkPlayers[0].moderator`, выставляется хостом через `MODERATOR` пакет).
5. **Lua sync table:** `smlua_sync_table.c:572` (`SOFT_ASSERT(NT_SERVER)`) — хост отвечает на `LUA_SYNC_TABLE_REQUEST` напрямую (как моды).

**Проверка:** пир меняет сейв (звезда) — хост сохраняет, остальные пиры видят через `SAVE_SET_FLAG` broadcast от хоста (проверить: хост ретранслирует сейв-флаги всем? Сейчас сервер не ретранслирует `SAVE_*` — проверить и при необходимости добавить хост→все broadcast для `SAVE_SET_FLAG/REMOVE_FLAG`, иначе пиры разойдутся по звёздам. Это важный подшаг: **сейв-флаги должны идти хост→все**, а не только пир→хост). Мод-скачивание хост→джойнер работает; кик дропает цель у всех; бан по Discord ID работает после смены IP.
**Файлы:** `packet_save_*.c`, `packet_mod_list.c`, `packet_download.c`, `packet_kick.c`, `packet.c` (бан), `ban_list.c`, `moderator_list.c`, `network.c` (`network_allow_mod_dev_mode`), `smlua_sync_table.c`.

### Фаза 6. UI / конфиг / CLI (удалить CoopNet, оставить только P2P)

**Цель:** пользователь видит только P2P-хост/джойн, CoopNet и Socket UI удалены.

1. `djui_panel_host.c`: убрать ветвления `NS_SOCKET/NS_COOPNET` (порт vs пароль), оставить порт + показ публичного endpoint'а + invite-код (`p2p:IP:PORT`). `djui_panel_host_message.c`: заменить предупреждение про Socket (`WARN_SOCKET`) на предупреждение про NAT/port forwarding (`WARN_P2P_NAT` — добавить в `lang/*`).
2. `djui_panel_join_direct.c`: `network_set_system(NS_P2P)`, `network_init(NT_CLIENT)`. Парсер `IP:порт` переиспользовать как есть.
3. Удалить `djui_panel_join_lobbies.c`, `djui_lobby_entry.c`, `djui_panel_join_private.c` (CoopNet-специфичные), `djui_panel_join.c` (выбор Socket/CoopNet) — заменить на прямой P2P-джойн. `djui_panel_host_settings.c`: убрать `configNetworkSystem == NS_SOCKET` проверки (dev-mode чекбокс всегда доступен хосту).
4. `configfile.h/.c`: удалить `configNetworkSystem`, `configCoopNetIp/Port`, `configPassword`, `configDestId`; добавить `configP2pPort`, `configP2pPublicIp`. Миграция конфига: старые ключи игнорируются (не падать).
5. `cliopts.h/.c`: удалить `--server/--client/--coopnet`, добавить `--p2p-host/--p2p-join/--p2p-public-ip`. `pc_main.c:587-610`: переписать ветвления под P2P.
6. `discord_activity.c`: invite = `p2p:IP:PORT` (из `get_lobby_id/secret` P2P-транспорта). `NetworkSystem::get_lobby_id/secret` — оставить, P2P реализует.
7. `Makefile`: `COOPNET ?= 0` (или удалить флаг), убрать линковку `lib/coopnet/*`, `SRC_DIRS` — только `p2p` (старые `socket`/`coopnet` ещё в дереве, но не в сборке — см. фазу 7).

**Проверка:** сборка без CoopNet (`make COOPNET=0`) работает; UI хост/джойн только P2P; `-fanalyzer` без новых предупреждений; harness'ы зелёные.
**Файлы:** `djui/*`, `configfile.*`, `cliopts.*`, `pc_main.c`, `discord_activity.c`, `Makefile`, `lang/*` (новые строки).

### Фаза 7. Удаление старых транспортов + финальная чистка

**Цель:** в дереве остаётся только P2P, нет мёртвого кода.

1. Удалить `src/pc/network/socket/*`, `src/pc/network/coopnet/*`, `lib/coopnet/*` (или оставить `lib/coopnet` в `.gitignore` как архив — решить: удалить из репозитория, т.к. бинарьи больше не нужны).
2. `network.h`: удалить `NS_SOCKET`, `NS_COOPNET`, `requireServerBroadcast`, `gNetworkServerAddr`. `network.c:network_set_system` — только `NS_P2P` (или удалить функцию, `gNetworkSystem = &gNetworkSystemP2p` всегда).
3. `Makefile`: удалить `COOPNET` блок (строки 52–53, 890–918, 1004–1007, 1159–1160, 1550), `SRC_DIRS` без `socket`/`coopnet`.
4. Переименовать (опционально, отдельным коммитом): `NT_SERVER/NT_CLIENT` → `NT_HOST/NT_PEER`, `gNetworkPlayerServer` → `gNetworkPlayerHost`, `NPT_SERVER` → `NPT_HOST`, `PACKET_DESTINATION_SERVER` → `PACKET_DESTINATION_HOST`. Это большой механический рефактор — делать только после зелёных фаз 1–6, с CBMC-проверкой, что ничего не потерялось.
5. `src/game/*`: проверить оставшиеся `gNetworkType` использования (`level_update.c`, `mario.c`, `obj_behaviors.c`, `save_file.c`, `spawn_object.c`) — там только `NT_NONE` проверки и `headlessServer` (удалить `headlessServer` из `ServerSettings`, т.к. headless больше нет). Не трогать остальную игровую логику.

**Проверка:** `grep -r "NS_SOCKET\|NS_COOPNET\|COOPNET\|gNetworkServerAddr\|requireServerBroadcast" src Makefile` — пусто; полная сборка + harness'ы + CBMC зелёные; 3-процесный тест на localhost.
**Файлы:** удаление `socket/*`, `coopnet/*`, `lib/coopnet/*`, правки `network.h/.c`, `Makefile`, `obj_behaviors.c`/`djui_panel_playerlist.c`/`packet_player.c` (headless).

### Фаза 8. Миграция хоста (опционально, после MVP) + hardening

**Цель:** если хост вышел, сессия не умирает.

1. Детект: пиры дропают хоста по таймауту (фаза 3 уже дропает любого пира). При дропе хоста — выборы нового хоста: наименьший `globalIndex` среди живых (уже есть `get_network_player_smallest_global` — переиспользовать).
2. Передача авторитета: новый хост должен иметь канонический сейв (последний сейв от старого хоста — пиры должны кэшировать последний `JOIN` EEPROM + `SAVE_*` флаги; или новый хост запрашивает сейв у любого пира — нужен новый `PACKET_SAVE_SYNC_REQUEST/RESPONSE`).
3. `sessionToken` перегенерируется, все пиры пере-punch'ятся (endpoint'ы не меняются, только роли).
4. `ServerSettings` и моды: новый хост уже имеет их (получил при джойне) — переиспользовать.

**Проверка:** килл хоста в 3-процесном тесте — сессия продолжается, сейв не откатывается дальше, чем на N секунд. CBMC на выборы хоста (детерминированность: все пиры выбирают одного).
**Файлы:** новые `packet_host_migration.c`, `network_player.c`, `packet_save_*.c`. **Не делать в MVP**, если время ограничено — задокументировать как «хост вышел = сессия закрыта» (текущее поведение при закрытии сервера).

**Выполнено** (см. `tests/p2p/BASELINE.md`, раздел «Фаза 8»): выборы = наименьший connected `globalIndex` (все пиры с одинаковым connected-множеством выбирают одинаково; расхождения разрешает порядок `(epoch, global)` в `PACKET_HOST_MIGRATION`); новый хост персистит свой сошедшийся `gSaveBuffer` (отдельный save-sync не нужен — буферы сходятся ретрансляцией фазы 5; откат ограничен окном «хост применил, но не успел разослать»); `sessionToken` ротируется, endpoint'ы/punch не трогаются; сейв при килле хоста в 3-процесном harness'е не теряется. Известные ограничения: partition даёт временно двух хостов (лечится epoch>global при слиянии); invite по старому адресу мёртв — нужен новый invite от промоутившегося хоста (поздний джойн после миграции поддержан: JOIN несёт `hostGlobal`).

### Фаза 9. NAT-обнаружение, резервный канал через хоста, отдельный релей + invite UX

**Цель:** подключение работает и за CGNAT — без ручной настройки роутера.

1. **Авто-детект NAT** (`src/pc/network/p2p/natdetect.c`): STUN Binding (RFC 5389, XOR-MAPPED-ADDRESS) на главном сокете — только через `MSG_PEEK`, потребляется только свой ответ по transaction ID, игровые пакеты не теряются; глобальный IPv6; UPnP IGD (проброс порта, WANIP/MappedIPAddress); классификация `PUBLIC/FORWARDED/MAPPED/IPV6/CGNAT` (CGNAT-детект по private/shared диапазонам `100.64.0.0/10`, `10/8`, `172.16/12`, `192.168/16` в mapped-адресе). Результат кэшируется; UPnP можно отключить (`p2p_upnp=0`).
2. **Резервный канал через хоста:** если прямой путь к пиру не пробит за 120 кадров — трафик идёт конвертом `0xFE` через хоста (хост вскрывает и форвардит обоим). Mesh остаётся mesh'ем там, где punch сработал.
3. **Отдельный релей** (`tools/p2p_relay.c`, порт UDP 7779 по умолчанию): тупой форвардер комнат по коду (u32-хеш кода в заголовке `room|type|...`, JOIN_ROOM/ASSIGN/DATA/FROM). Игрок на машине с публичным IP запускает его; игра ходит через него конвертом `0xF2` — работает в любой топологии NAT, включая symmetric↔symmetric. Релей не видит ключей и не авторитетен: пакеты зашифрованы логикой игры (как и раньше), он только пересылает датаграммы внутри комнаты.
4. **Invite UX:** кнопка Copy на панели хоста (invite собирается автоматически: реле > публичный IP из конфига > детектнутый endpoint > LAN), кнопка Paste на панели join, парсер `p2p-relay:IP:PORT:CODE` (IP/хостнейм/`[IPv6]`, порт по умолчанию 7779), последний введённый invite запоминается (`coop_last_invite`) и подставляется сам. Подсказка CGNAT на панели хоста объясняет пользователю, что делать (релей или проброс не поможет).

**Проверка:** `tests/p2p/harness_natdetect.c` (STUN-парсер, классификация, CGNAT-детект) в `run.sh`; relay — python-интеграционный тест (комнаты, слоты, broadcast, изоляция). **Файлы:** `natdetect.h/.c`, `tools/p2p_relay.c`, конверты в `p2p.c`, конфиг (`p2p_relay`, `p2p_room`, `p2p_upnp`, `coop_last_invite`), CLI (`--p2p-relay`, `--p2p-room`), панели host/join, lang EN/RU.

**Выполнено** (коммит `d3c0680`): см. `tests/p2p/BASELINE.md`, раздел «Фаза 9». Известное ограничение: конверт через хоста и релей добавляют задержку (один дополнительный хоп); при symmetric↔symmetric без релея по-прежнему никак.

---

## 4. Проверка каждого шага: CBMC + gcc (детально)

### 4.1. gcc-инструментарий (всегда, каждый шаг)

- **Компиляция:** `make -j` с `-Wall -Wextra -Werror` (уже в `Makefile` частично — добавить `-Wextra` для `src/pc/network/**` на время миграции). Любое новое предупреждение = стоп шага.
- **`-fanalyzer` (gcc 12):** `gcc -fanalyzer -c src/pc/network/p2p/p2p.c ...` — ловит утечки, дабл-фри, use-after-free в `packet_reliable`/`packet_ordered` списках (там ручной `calloc/free` + `remove_node_from_list` — самое рискованное место). Baseline фазы 0, новые предупреждения = стоп.
- **ASan/UBSan harness'ы:** `tests/p2p/run.sh` собирает каждый harness с `-fsanitize=address,undefined -fno-sanitize-recover=all -g` и гоняет. Ловят OOB в `packet_write/read` (буфер 3000), переполнения `cursor`, UB в `packet_hash` (сдвиги).
- **Ручной 3-процесный тест:** хост + 2 пира на localhost (`--p2p-host 7777`, `--p2p-join 127.0.0.1 7777` ×2), проверка логов (`LOG_INFO` уже есть везде) + `djui` попапов. Каждый шаг фазы 3–5 требует этого теста.

### 4.2. CBMC (критичные инварианты)

CBMC в песочнице отсутствует (`which cbmc` — пусто), но бинарь можно скачать с GitHub releases (разрешённый хост). SeaHorn практически невозможен (нужен LLVM + clang, отсутствуют) — CBMC единственный формальный инструмент.

Что проверять CBMC (по приоритету):

| Инвариант | Файл/функция | Свойство |
|---|---|---|
| Границы буфера пакетов | `packet_read_write.c:packet_write/read` | `cursor + length < PACKET_LENGTH` всегда; `packet_write` не пишет за `buffer[3000]`; `packet_read` не читает за `dataLength`. |
| Round-trip | `packet_init` → `packet_write` → `packet_initial_read` → `packet_read` | Все поля возвращаются как записаны, `error/writeError` не выставляются при валидных данных. |
| Маппинг индексов | `network_utils.c` | `local→global→local` и `global→local→global` — тождество для всех `0..15`; `local 0` всегда self; нет OOB в `gNetworkPlayers[]`/`gMarioStates[]`. |
| Reliable-список | `packet_reliable.c:remove_node_from_list` | Нет дабл-фри, нет потери узлов, `head/tail` консистентны; `network_forget_all_reliable` не пропускает `keepSendingAfterDisconnect`. |
| Ordered-таблица | `packet_ordered.c` | `processSeqId` монотонна, нет обработки одного пакета дважды, нет потери при перестановке. |
| SyncId-блоки | `sync_object.c:sync_object_get_available_local_id` | ID в `[ (global+1)*4096, (global+2)*4096 )`, нет коллизий между игроками. |
| Punch-таблица | `p2p.c` (фаза 2) | Индексы `0..MAX_PLAYERS`, `endpoint` не читается до `punched`, `sessionToken` проверяется. |

Как гонять: `cbmc tests/p2p/cbmc/cbmc_packet_rw.c src/pc/network/packets/packet_read_write.c --unwind 10 --bounds-check --pointer-check` (пример). Каждый CBMC-файл — маленький harness с `__CPROVER_assert`, без зависимости от всей игры (стабы для `gCurrCourseNum` и т.д.).

### 4.3. Что CBMC/gcc не проверяют (нужен ручной тест)

- Реальный NAT traversal (нужны два разных NAT, порты, файрволы) — только ручной тест с реальными машинами / контейнерами с `iptables`.
- Игровой геймплей (звёзды, монеты, объекты) — только ручной 3-процесный тест + `DEBUG_SYNC` пакеты (`packet_debug_sync.c` уже есть для рассинхрона).
- Производительность mesh (O(N²) пакетов: при 16 игроках каждый шлёт 15 копий `PLAYER`/`OBJECT` — проверить, что rate-limit `MAX_PACKETS_PER_SECOND_PER_PLAYER (100)` в `network_send_to` не душит mesh; при необходимости поднять лимит для P2P).

---

## 5. Риски, ограничения и открытые вопросы

### 5.1. NAT (главный риск P2P без CoopNet)

- **Cone NAT (full/restricted/port-restricted) ↔ Cone NAT:** hole-punching работает (классика).
- **Symmetric NAT ↔ Symmetric NAT:** не работает без реле. Нужен TURN-релей или port forwarding. В MVP — понятная ошибка + документация («откройте порт 7777/UDP или используйте IPv6»). Полноценный TURN — отдельная фаза (нужен свой TURN-сервер, это уже не «чистый P2P»).
- **IPv6:** если у обоих пиров есть глобальный IPv6, NAT нет, punch тривиален. P2P-транспорт должен поддерживать IPv6 из коробки (сокет уже IPv6, `resolve_domain` уже умеет).
- **Хост за NAT:** хост должен знать свой публичный endpoint. MVP: ручной ввод (`--p2p-public-ip`) + авто-детект из первого `JOIN_REQUEST`. Без этого хост за NAT недостижим.

### 5.2. Хост как SPOF (следствие выбора «хост — авторитет»)

- Хост вышел → сессия закрыта (MVP) или миграция (фаза 8). Это осознанный компромисс: полный децентрализованный консенсус (выбор `globalIndex`, сейв, кик) — на порядок сложнее и рискованнее рассинхрона. Если позже понадобится «настоящий» P2P без хоста — это отдельный проект (CRDT для сейва, Paxos/Raft для `globalIndex`, голосование для кика).
- Сейв только у хоста: при миграции сейв может откатиться. Митигация: пиры кэшируют последний EEPROM + флаги (фаза 8).

### 5.3. Безопасность

- Текущий `packet_hash` — XOR, не защита от spoof'а. В mesh любой пир может слать пакеты от имени другого (`globalIndex` в пакете). `packet_spoofed` проверяет `localIndex` vs `globalIndex` по таблице пиров, но таблица строится из входящих пакетов — подделка возможна. MVP: `sessionToken` в punch + проверка endpoint'а (пакет принимается только от известного endpoint'а). Полноценно: HMAC на пакет с сессионным ключом (фаза hardening, после MVP).
- Бан по IP не работает (NAT/динамика). Переход на Discord ID (фаза 5) — обязательно.

### 5.4. Масштаб mesh

- При `MAX_PLAYERS = 16`, mesh = 15 копий каждого broadcast-пакета. `PACKET_PLAYER` (~300 байт) × 15 × 60fps × 16 игроков ≈ 4 МБ/с на пир — много, но в пределах UDP. Rate-limit 100 пак/с на пира может душить — проверить в фазе 3 и при необходимости поднять для P2P или фильтровать по дистанции/зоне строже (уже есть `levelAreaMustMatch` — в mesh каждый шлёт только пирам в той же зоне, это сильно снижает трафик).

### 5.5. Открытые вопросы (требуют решения до фазы 2)

1. **Формат invite-кода:** `IP:порт` (как сейчас) или короткий код (нужен rendezvous-сервер для разрешения кода → endpoint, что противоречит «без сервера»)? Предложение: MVP — `IP:порт`, короткий код — фаза 8+ с лёгким rendezvous (только signaling, не игровой трафик).
2. **STUN:** нужен ли свой echo-сервер для авто-детекта публичного endpoint'а, или достаточно ручного ввода + авто-детекта из `JOIN_REQUEST`? Предложение: MVP — без STUN, ручной ввод для хоста за NAT.
3. **Совместимость:** старые клиенты (Socket/CoopNet) не смогут зайти в P2P-сессию (формат `JOIN` меняется). Нужна ли обратная совместимость (P2P-хост принимает Socket-джойнеров)? Предложение: нет, чистая замена, версия в `JOIN` уже проверяется.
4. **Headless:** удалять полностью или оставить хост без рендера для слабых машин? Предложение: удалить (выбор «remove_socket»), хост — обычный пир.

---

## 6. Что НЕ трогаем (защита от scope creep)

- `src/game/*` (кроме `NT_NONE` проверок и `headlessServer` в `obj_behaviors.c`/`packet_player.c`): геймплей, физика, поведение объектов — не трогать.
- `src/pc/lua/*` (кроме `smlua_sync_table.c` серверной ветки и `network_is_server` семантики): Lua API не меняется, моды продолжают работать.
- `src/pc/mods/*`, `src/pc/audio/*`, `src/pc/gfx/*`, `src/pc/controller/*`, `src/pc/fs/*`: не трогать.
- `src/pc/discord/*` (кроме invite-строки), `src/pc/mumble/*`: не трогать.
- `src/pc/network/packets/packet_player.c` / `packet_object.c` (формат данных): не менять, только маршрутизация.
- `include/*`, `levels/*`, `actors/*`, `sound/*`, `textures/*`: не трогать.

---

## 7. Порядок работ и оценка

| Фаза | Содержание | Оценка* |
|---|---|---|
| 0 | Harness'ы + CBMC/gcc baseline | 1–2 дня |
| 1 | Убрать серверный релей | 1 день |
| 2 | `NS_P2P` + hole-punching | 3–5 дней (самая сложная) |
| 3 | Mesh-маршрутизация | 2 дня |
| 4 | Join + level sync без медиации | 3 дня |
| 5 | Авторитет хоста (сейв/моды/кик/бан) | 2 дня |
| 6 | UI/конфиг/CLI | 2 дня |
| 7 | Удаление старых транспортов | 1 день |
| 8 | Миграция хоста (опционально) | 3–5 дней |
| 9 | NAT-детект + резерв через хоста + релей + invite UX | 2–3 дня |

\* Оценка для одного разработчика, знакомого с кодом, без учёта ручного NAT-тестирования на реальных машинах (добавить 2–3 дня на это).

**Рекомендуемый MVP:** фазы 0–7 без миграции хоста (фаза 8 — отдельно). После фазы 7 — P2P-сессия работает на localhost и в LAN, hole-punching работает для Cone NAT, symmetric NAT — с понятной ошибкой.

---

## 8. Критерии готовности (Definition of Done)

- [ ] `grep -r "NS_SOCKET\|NS_COOPNET\|COOPNET\|requireServerBroadcast\|gNetworkServerAddr" src Makefile` — пусто.
- [ ] `make -j` собирается с `-Wall -Wextra -Werror -fanalyzer` без новых предупреждений.
- [ ] `tests/p2p/run.sh` зелёный (ASan/UBSan).
- [ ] CBMC: все инварианты из §4.2 доказаны (или контрпримеры исправлены).
- [ ] 3-процесный тест на localhost: хост + 2 пира, `PLAYER`/`OBJECT`/`CHAT`/`LEVEL`/`SAVE`/`MODS`/`KICK` работают, хост не ретранслирует игровой трафик.
- [ ] Hole-punching тест: два пира за разными NAT (Cone) соединяются без port forwarding; symmetric NAT даёт понятную ошибку.
- [ ] Код, не относящийся к мультиплееру, не изменён (`git diff --stat` только `src/pc/network/**`, `src/pc/djui/djui_panel_host/join*`, `src/pc/configfile.*`, `src/pc/cliopts.*`, `src/pc/pc_main.c`, `Makefile`, `tests/p2p/*`, `docs/p2p_plan.md`).
