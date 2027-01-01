# Фаза 0 (P2P): baseline проверок

> База: `8cd6e59` (ветка `arena/3df44688-sm64coopdx`). Код игры **не изменялся** —
> только `tests/p2p/*`, `docs/p2p_plan.md`, `.gitignore`.
> Проверено: gcc 12.2.0 (Debian), `-fsanitize=address,undefined`.

## Что зелёно (`./tests/p2p/run.sh`)

| Harness | Что линкует | Результат |
|---|---|---|
| `harness_packet_rw` | настоящий `packet_read_write.c` | PASS (~45 checks: round-trip AREA/LEVEL/NONE, хэш, границы 3000, duplicate, ordered-заголовок) |
| `harness_mapping` | настоящий `network_utils.c` | PASS (NT_SERVER identity; NT_CLIENT биекция для self=1..15) |
| `harness_reliable` | настоящие `packet_reliable.c` + `packet_read_write.c` | PASS (remember/ACK/resend, исчерпание 14 resend'ов, forget_from, keepSending через forget_from) |
| `harness_ordered` | настоящий `packet_ordered.c` | PASS (reorder, дубли, независимые группы/отправители, timeout-clear, clear_table) |
| `harness_sync_id` | настоящий `sync_object.c` | PASS (блоки `(g+1)*4096` для g=0..15 попарно непересекающиеся, loading-id < 4096) |

Harness'ы компилируют **настоящие** сетевые `.c` со стабными заголовками
(`tests/p2p/stubs/` подменяет `types.h`, `game/area.h`, `pc/debuglog.h` и др.),
поэтому SDL/ROM для фазы 0 не нужны. Фейковые часы и перехват
`network_send_to`/`packet_process` — в `harness_common.c`.
Приём пакета моделируется как в игре: `cursor = 3` (network.c:420).

## XFAIL — подтверждённые баги фазы 0 (ИСПРАВЛЕНО в фазе 1)

1. **`network_forget_all_reliable` удаляет не те узлы** (`packet_reliable.c:47-61`):
   цикл всегда вызывает `remove_node_from_list(head)`, а не `(node)`.
   При смеси keepSending/обычных пакетов keepSending-пакет теряется,
   а обычный остаётся. Воспроизведено: `harness_reliable_bug` —
   после forget_all выживает seq=3 вместо keepSending seq=1.
   Та же семантика смоделирована в `cbmc/cbmc_reliable_list.c`
   (контрпример при keep={T,F,F}). **Исправлено в фазе 1** (`remove_node_from_list(node)`),
   регрессия — `test_forget_all_keep_mix` в `harness_reliable.c`.
2. **OOB в ordered-таблице при `globalId == MAX_PLAYERS`** (`packet_ordered.c:125`,
   проверка `> MAX_PLAYERS` в add/clear/clear_table пропускает 16):
   UBSan — `index 16 out of bounds for type 'OrderedPacketTable *[16]'`.
   Воспроизведено: `harness_ordered_oob`. **Исправлено в фазе 1** (`>= MAX_PLAYERS` во всех
   трёх guard'ах), регрессия — `test_global_id_at_max_dropped` в `harness_ordered.c`.

## Наблюдения (зафиксированы тестами как baseline-поведение)

3. **`packet_write` никогда не выставляет `writeError`** в release-сборке:
   `SOFT_ASSERT` делает `return` до `packet->writeError = true`
   (`packet_read_write.c:136-141`). Переполнение буфера 3000 — молчаливый no-op
   (в DEVELOPMENT — abort). Вызывающие (напр. `network_remember_reliable`) на
   `writeError` полагаются зря. Harness проверяет текущее поведение + комментарий.
4. **Невыровненный u16 store в `packet_set_ordered_data`** (`packet_read_write.c:230`,
   запись по `buffer+8` через `(u16*)`) — UBSan alignment. В harness'ах
   `-fno-sanitize=alignment` отключён осознанно (см. run.sh), на целевых x86/ARM работает.
5. **Backoff в reliable целочисленный**: `(sendAttempts / MAX_RESEND_ATTEMPTS)` —
   целочисленное деление, при attempts<15 scalar всегда 0, интервал растёт линейно
   (`attempts * 0.07`). Поведение не баг, но «экспоненциального» backoff нет.
   Подтверждено числом: ровно 14 resend'ов до drop (harness_reliable).
6. **Маппинг при self-global==0 вырожден**: local 0 и local 1 оба → global 0
   (`network_utils.c`, клиентская ветка). В нынешней модели недостижимо
   (global 0 — всегда хост), в mesh-фазе 3 перепроверить.
7. **`sync_object_set_id` для объекта без ctx** возвращает `true`, но `oSyncID`
   остаётся 0 (id не регистрируется). Зафиксировано тестом как quirk baseline.

## gcc -fanalyzer baseline

`./tests/p2p/run.sh --fanalyzer` → `tests/p2p/fanalyzer_baseline.txt`:
**10 предупреждений** на 5 файлах (packet_read_write/reliable/ordered,
network_utils, sync_object): 5× leak, 5× dereference of possibly-NULL
(неchecked calloc/malloc: `packet_reliable.c:100`, `packet_ordered.c`, `sync_object.c`).
По плану §4.1 новые предупреждения при следующих фазах = стоп шага.
Существующие в фазе 0 не чинены.

## Полная сборка игры (baseline)

ROM и SDL2 принёс пользователь (архив `1.7z`): `baserom.us.z64` — US 1.0,
SHA1 `9bef1128717f958171a4afac3ed78ee2bb4e86ce` совпал с `sm64.us.sha1`;
`libsdl2-2.0-0` / `libsdl2-dev` версии `2.26.5+dfsg-1` (Debian 12, amd64).

Обе конфигурации собраны полностью (`-j2`, плюс `DISCORD_SDK=0 UPDATER=0 ICON=0` —
отключены только опциональные зависимости, на сетевой код не влияют):

| Конфигурация | Бинарь | Размер | SHA256 |
|---|---|---|---|
| `COOPNET=1` | `build/us_pc/sm64coopdx` | 87 662 472 | `a5e387026f3ceb1a2fb8823ca641d451c4efbf7d1bebd4bd23824f90b56b3a5f` |
| `COOPNET=0` | `build/us_pc/sm64coopdx` | 85 807 096 | `93070194e9ffeddd4247450b781c4601b81fad5621c23f5b15ab47ff1b9285d8` |

Воспроизводимо (`tests/p2p/sandbox/`):
- sysroot из `.deb` (`dpkg-deb -x`) + `CPATH`/`LIBRARY_PATH`/`LD_LIBRARY_PATH`
  на sysroot, fake `sdl2-config` (с multiarch-include для Debian SDL2),
  python-shim для `hexdump` (используется в генерации звука);
- заголовки: curl 7.88.1 (`include/curl` с GitHub), GLES2/KHR (Khronos
  OpenGL/EGL Registry с GitHub), `zlib.h` — из node в системе;
  симлинки `libz.so`/`libcurl.so` на системные runtime-библиотеки;
- stub-библиотеки (`gen_stub_libs.py`): `libGL` + 15 транзитивных либ
  `libSDL2.so` (asound, pulse, wayland-*, xkbcommon, libdecor, samplerate,
  drm, gbm, Xi, Xfixes, Xrandr, Xcursor, Xss) с настоящими soname и
  версиями символов — Mesa/ALSA/Wayland в песочнице нет;
- команды: `tests/p2p/sandbox/build_sandbox.sh COOPNET=1` и `... COOPNET=0`
  (между конфигурациями нужен `make clean`).

**Оговорка:** бинарь линкуется и стартует (`--help` работает, CLI до SDL-init),
но полноценно играть в песочнице нельзя: stub `libGL`/транзитивные либы +
нет дисплея. Для запуска нужны настоящие `libgl1-mesa*`/`libglew*`/`libasound2`/
`libpulse0`/wayland-библиотеки. Для проверки следующих фаз («компилируется и
линкуется») этой схемы достаточно; `run.sh` harness'ы от GL не зависят.

## Что НЕ получилось в песочнице (честные пробелы фазы 0)

- **CBMC не запущен**: `api.github.com` отвечает (latest = cbmc-6.11.0),
  но редирект на `release-assets.githubusercontent.com` режется прокси
  (curl 35 SSL_ERROR_SYSCALL). Готово вместо запуска:
  модели `tests/p2p/cbmc/cbmc_packet_rw.c` (границы 3000 — ожидается SUCCESS),
  `cbmc_mapping.c` (биекция — ожидается SUCCESS),
  `cbmc_reliable_list.c` (баг #1 — ожидается контрпример),
  и `tests/p2p/cbmc/fetch_cbmc.sh` (скачает бинарь в `cbmc/bin/`, в git не коммитится).
  `run.sh` сам подхватит CBMC, когда он появится (PATH или `cbmc/bin/`).

## Критерии готовности фазы 0 (план §3, фаза 0)

- [x] `tests/p2p/run.sh` зелёный на чистом дереве (включая ожидаемые падения xfail).
- [x] Harness'ы: packet_rw, reliable, ordered, mapping, sync_id — все из плана.
- [x] gcc `-fanalyzer` baseline записан (10 предупреждений, файл в репозитории).
- [ ] `cbmc --version` работает — **в песочнице недоступно (прокси)**, шаг: на машине пользователя `./tests/p2p/cbmc/fetch_cbmc.sh && ./tests/p2p/run.sh`.
- [x] Базовая сборка `make` (COOPNET=1/0) — обе конфигурации собраны (см. раздел «Полная сборка игры» выше, хэши зафиксированы).

Следующая фаза по плану: фаза 1 — убрать серверный релей
(`network.c:319,384`, `packet.c:206,224`), транспорты пока старые.
Открытые вопросы к фазе 2 (invite-формат, STUN, совместимость) — план §5.5.

## Фаза 2. Транспорт NS_P2P + UDP hole-punching (выполнена)

Добавлен новый транспорт `NS_P2P` рядом со старыми (старые не удалены —
это фаза 7), план §3 фаза 2:

- `src/pc/network/p2p/p2p.{c,h}` — `NetworkSystem` на голом UDP:
  переиспользует только платформные `socket_initialize/shutdown`
  (`socket_linux.c`/`socket_windows.c`); таблица пиров
  `sPeers[localIndex]` (endpoint, `punched`, networkId); endpoint хост
  узнаёт из source-адреса `JOIN_REQUEST` через `save_id` (как socket-
  транспорт), клиент — из конфига (`configJoinIp/Port`, IPv4 мапится в
  IPv6-форму dual-stack сокета); `recvfrom` идентифицирует отправителя
  по таблице, неизвестный → `UNKNOWN_LOCAL_INDEX`.
- `PACKET_P2P_PUNCH`/`PACKET_P2P_PUNCH_ACK` (`packets/packet_p2p.c`,
  значения добавлены в конец enum — нумерация остальных не сдвинулась):
  формат — `sessionToken (u64)`. Хост генерирует токен при `initialize`;
  пир выучивает его из `PUNCH_ACK` хоста (learning flow: хост принимает
  `token==0` от уже привязанного endpoint'а и отвечает ACK с токеном).
  `update()` шлёт `PUNCH` неподбитым пирам каждые ~0.5 с: клиент — хосту,
  хост — каждому подключённому клиенту. После ~10 с безуспеха у клиента —
  `djui_popup` про строгий NAT (без авто-shutdown, см. отклонения ниже).
- Регистрация: `NS_P2P` в `enum NetworkSystemType`, ветка в
  `network_set_system` и в reconnect-пути, `PUNCH/_ACK` добавлены в
  `network_allow_unknown_local_index`, `Makefile` `SRC_DIRS +=
  src/pc/network/p2p`. Выбор транспорта: CLI `--p2p` вместе с
  `--server`/`--client` (полноценные UI/конфиг — фаза 6).
- **Gate в send:** игровые пакеты адресату с `punched == false` транспорт
  молча дропает (кроме слота 0 у клиента и самих punch-пакетов). Это
  осознанное отклонение от плана («слать всем»): до punch'а пакет всё
  равно не пройдёт сквозь NAT, а reliable-уровень и ретрансмит
  `JOIN_REQUEST` закрывают старт после пробития. Проверено harness'ом.
- **Отклонения от плана §3 фаза 2:** формат PUNCH без
  `globalIndex`/`endpointString` (endpoint-signaling пирам — фаза 4,
  `p2p_set_peer_endpoint` для него готов); интервал punch'а 0.5 с вместо
  100 мс; таймаут без `network_shutdown`; `get_lobby_id/secret` пока
  пустые (`p2p:IP:PORT` invite — фаза 6); отдельные
  `configP2pPort/configP2pPublicIp` и `--p2p-host/--p2p-join` не заведены
  (переиспользуются host/join-конфиг и `--server/--client` + `--p2p`).

Проверка фазы 2:

- `./tests/p2p/run.sh` — **ALL GREEN**, включая новый
  `harness_p2p`: fork хост+пир на настоящем UDP loopback —
  привязка endpoint'а по JOIN, дроп игрового пакета до punch'а,
  `PUNCH`/`PUNCH_ACK` до `punched` с обеих сторон, пир выучил
  sessionToken хоста, после punch'а игровой пакет проходит (5/5 прогонов).
- `gcc -fanalyzer` по расширенному списку (добавлены `p2p.c`,
  `packet_p2p.c`; понадобились stub'ы `pc/djui/djui_popup.h` и extern'ы
  конфига в stub `pc/configfile.h`) — **0 предупреждений** в новом коде;
  baseline как прежде 10 предупреждений старого кода, диффа нет.
  Анализатор сразу нашёл и мы починили непроверенный `malloc` в
  `ns_p2p_dup_addr`.
- Полные сборки в песочнице (`tests/p2p/sandbox/build_sandbox.sh`):
  COOPNET=1 — OK, SHA256 `64c35221bd448a5ab1e740d8861faf5f32e3b1c1bfcb317bed689c8b7bdf039f`;
  COOPNET=0 — OK, SHA256 `8ee709a18c17a3bbb148c259ebaea552ff4473f2cec7180437aae950a28409d8`.
  `--help` обоих бинарей показывает `--p2p`.
  (В свежей песочнице не хватало stub-`libGL` — рецепт:
  `python3 tests/p2p/sandbox/gen_stub_libs.py gl build/us_pc <libdir>`.)
- CBMC по-прежнему недоступен в песочнице (прокси режет
  release-assets) — модели прежние, на `p2p`-таблицу модель не писалась:
  индексы везде ограничены `MAX_PLAYERS` guard'ами, что подтверждает
  `-fanalyzer` (bounds) и harness.

Чего фаза 2 ещё не делает (следующие фазы): peer↔peer signaling
endpoint'ов через хоста и punch к обычным пирам (фаза 4 — `JOIN` пока
не раздаёт endpoint'ы, клиенты знают только хоста); endpoint-валидация
принятых пакетов вместо серверной проверки фазы 3; UI выбора P2P и
invite-формат (фаза 6). Symmetric NAT ↔ symmetric NAT без реле
по-прежнему не пробивается (принятый риск плана).

Ручная проверка на машине пользователя (две копии игры):
хост `sm64coopdx --p2p --server 7777`, пир `sm64coopdx --p2p --client <IP хоста> 7777`.

## Фаза 3. Mesh-маршрутизация и endpoint-валидация (выполнена)

План §3 фаза 3 — «сервер как единственный собеседник» убран:

- **`network_player_update` (mesh liveness):** пинг всем уже был; таймаут
  теперь единый для всех ролей (раньше клиент следил только за сервером и
  при его молчании завершал сессию) — молчащий пир дропается через
  `network_player_disconnected`, остальным keep-alive. Потеря хоста на
  клиенте по-прежнему завершает сессию (`disconnected(0)` → shutdown;
  миграция хоста — опциональная фаза 8). DEV-исключение для socket-
  транспорта сохранено дословно. Попутно: `network_receive` обновляет
  `lastReceived` и для слота 0 — на NS_P2P хост сидит в слоте 0 у клиента,
  иначе хост «умирал» по таймауту через 15 с.
- **`packet_leaving`:** отправка — broadcast всем пирам напрямую;
  приём — от любого пира, но анонс принимается только о самом отправителе
  или от хоста; чужой анонс не-хостом рефузится (закрыта дыра «любой пир
  отключает любого»).
- **`packet_kick` / `packet_network_players` (receive):** «только от
  сервера» → «только от хоста» (`network_global_index_from_local == 0`),
  до handshake'а (никого не подключено) поведение прежнее — принимаем.
  Запрос списка игроков и так шёл напрямую хосту.
- **`packet_sync_valid`:** параметр `informServer` удалён (и из декларации,
  и у всех 6 вызовов), отправка всегда прямому адресату, inform-серверного
  блока в receive нет; добавлен anti-spoof (`packet_spoofed` по
  fromGlobalIndex, как в chat/settings). Ветка «пометить себя» обобщена с
  хоста на любую роль.
- **`packet.c` endpoint-валидация (item 6 плана):** пакет обязан прийти с
  endpoint'а, привязанного к его `localIndex` в таблице транспорта
  (`dup_addr`+`match_addr`+`free`); отправитель, которого транспорт не
  идентифицировал (`UNKNOWN_LOCAL_INDEX`), допускается только для
  handshake-типов из `network_allow_unknown_local_index`. Серверная ветка
  с киком за неизвестного сохранена дословно и идёт раньше общей проверки.
  В allowlist добавлен `PACKET_JOIN` (на socket-клиенте до создания
  хост-пиpa JOIN приходит именно с UNKNOWN). Проверка generic по трём
  транспортам: socket (sockaddr), coopnet (u64 userId, dup=malloc),
  NS_P2P (таблица; там тривиально истинна — совместилась на recv).
  **`gNetworkServerAddr` удалён полностью** (определение, два free,
  extern, последнее присвоение в `packet_mod_list.c`).
- **`packet_spoofed` (item 7):** ранний `return false` по
  `requireServerBroadcast` убран — проверка globalIndex vs localIndex
  теперь всегда (socket-транспорт это тоже затрагивает: потребители —
  chat/player_settings/sync_valid; вызывающие передают global из тела
  пакета, у честных отправителей совпадает со слотом). Поле
  `requireServerBroadcast` остаётся до фазы 7.
- **`network_utils` mapping (item 8):** формула переписана без ветки по
  типу сети: хост = global 0, self = local 0, на пирах хост в слоте 1 —
  тождественный маппинг хоста теперь выводится из `selfGlobal == 0`.
  Побочный эффект (улучшение): убрано вырождение self=0 (коллизия
  local 0/1 → global 0), маппинг биективен для всех self 0..15.
  `network_is_server` — имя сохранено, смысл «мы хост». NULL-fallback
  для хоста до создания локального игрока — как раньше (identity).

Проверка фазы 3:

- `./tests/p2p/run.sh` — **ALL GREEN**. `harness_mapping` расширен:
  биекция теперь self 0..15 (629 проверок), вырожденный случай заменён
  регрессией исправленного поведения.
- `-fanalyzer`: добавлен `packet.c` (понадобился stub `zlib.h` —
  только декларации) — 0 предупреждений; список: packet_read_write,
  packet_reliable, packet_ordered, network_utils, sync_object, p2p,
  packet_p2p, packet — baseline как прежде 10 предупреждений старого
  кода (packet.c чист). `network_player.c` в список не добавлен:
  тянет настоящие игровые заголовки (Gfx/Controller), стабить весь мир
  ради одного файла не стали — проверен полной сборкой.
- Полные сборки в песочнице: COOPNET=1 — OK, SHA256 `e36c544c2b1060cf24b0f0fc7839a0b1e0ebfe95225a08c7b13bf699648198dc`;
  COOPNET=0 — OK, SHA256 `1ad9d74f876d3b1b19b021d0cd456c4b35981cbc407ea888c68c1fed5651f51e`.
- CBMC: по-прежнему недоступен в песочнице. Маппинг покрыт перебором
  harness'ом (все self × все индексы — то же, что доказал бы CBMC для
  этой арифметики); модель на `packet_spoofed` не писалась, её логика —
  одно сравнение после guard'ов, покрыта сборкой и ревью.

Чего фаза 3 ещё не делает: peer↔peer signaling endpoint'ов и punch к
обычным пирам при join (фаза 4 — там же `PEER_JOINED`, раздача
sessionToken всем, level/area sync без медиации); host-authority
(сейв/моды/бан по Discord ID — фаза 5); удаление `requireServerBroadcast`
и старых транспортов (фаза 7).

## Фаза 4. Join и level sync без серверной медиации (выполнена)

План §3 фаза 4. Предварительно закрыт латентный дефект фазы 2: таблица
NS_P2P индексируется NetworkPlayer localIndex'ами (хост у клиента — слот 1,
как у остальных транспортов), а не «слот 0 у клиента = хост». Endpoint
хоста до JOIN живёт в отдельном `sHostAddr` (резолв из конфига) и
переезжает в слот при `save_id`; до привязки пакеты хоста идут с
UNKNOWN и проходят только по allowlist'у фазы 3. Punch-состояние хоста
переносится при привязке. Клиент теперь punch'ит всех подключённых
пиров с известным endpoint'ом, не только хоста. Найденный при этом
реальный баг: `PUNCH_ACK` в ответ на pre-bind punch уходил на мёртвый
`localIndex=UNKNOWN` — хост мог никогда не узнать, что пир пробит
(лечится роутом через слот 0 + ACK-фиксом в `packet_p2p.c`).

- **Signaling (новый `packets/packet_peer.c`):**
  - `PACKET_PEER_ENDPOINTS` (хост→джойнер сразу после JOIN): все
    подключённые пиры с endpoint-строками. Отдельный пакет, а не поля в
    `NETWORK_PLAYERS`: бюджет 3000 байт не раздувается.
  - `PACKET_PEER_JOINED` (хост→всем): новый игрок (global, endpoint,
    модель/палитра/имя/discord) — существующие пиры создают игрока и
    биндят endpoint; идемпотентно при гонках с NETWORK_PLAYERS.
  - `PACKET_PEER_LEFT` (хост→всем): игрок ушёл по кику — мгновенный
    дроп у всех вместо таймаута. Отправляется из `network_send_kick`.
  - Все три — только от хоста; endpoint-строки — через новые опциональные
    callback'и транспорта `get_endpoint_str`/`set_endpoint_str`
    (`"IP:port"`, IPv6 в скобках; NS_P2P — настоящие, socket — только get,
    coopnet — NULL). Приём endpoint'а не создаёт игроков сам.
- **JOIN:** пакет дополнен `sessionToken` (u64 после eeprom; хост
  генерирует, legacy-транспорты пишут 0). Пир учит токен из JOIN
  (`p2p_set_session_token`) — peer↔peer punch'у он нужен до PUNCH_ACK.
  После JOIN хост шлёт `PEER_JOINED` всем и `PEER_ENDPOINTS` джойнеру.
- **Level/area sync:** `PACKET_CHANGE_LEVEL`/`PACKET_CHANGE_AREA`
  удалены из протокола (enum + dispatch + receive-обработчики).
  `network_send_change_level/area` теперь у любого пира локально
  выполняет прежний серверный `player_changed_*`: обновляет свой
  NetworkPlayer, ищет sync-valid пира в уровне/зоне, шлёт
  `LEVEL_REQUEST`/`LEVEL_AREA_REQUEST`/`AREA_REQUEST` напрямую ему или
  метит себя sync-valid. Спецкейс «хост отвечает себе сам» в request-
  отправителях обобщён на любую роль (отклонение от буквы плана:
  запрос самому себе пакетом не отправить в принципе; ветка остаётся
  как локальный shortcut).
- **`network_host_local_index()`** (network_utils): единая точка
  «где хост» (0 до join/на хосте, слот хоста после). Все
  `gNetworkPlayerServer->localIndex` в сети заменены на неё (join,
  network_players, download, lua_sync_table, mod_list ×5, save_file,
  command_mod, level_respawn_info, reliable resend JOIN_REQUEST,
  `network_send_to(PACKET_DESTINATION_HOST)`); NULL-guard'ы убраны
  там, где helper их воспроизводит фолбэком 0.
- Попутно: бан-кик в `packet_receive` шёл на слот 0 (на хосте — «сам
  себе», реально работал только через socket-трюк с sAddr[0]) —
  теперь по `p->localIndex`. Full-party кик неизвестному джойнеру
  остался через слот 0: NS_P2P на хосте роутит его на source последнего
  пакета (синхронно это отправитель JOIN_REQUEST).

Проверка фазы 4:

- `./tests/p2p/run.sh` — **ALL GREEN**. `harness_p2p` переписан под
  слот-модель (биндинг хоста при save_id внутри обработки пакета,
  перенос punched-состояния, 13 проверок). `harness_reliable` теперь
  линкует `network_utils.c` (нужен `network_host_local_index`).
- `-fanalyzer`: добавлены `packet_peer.c`, `packet_change_level.c`,
  `packet_change_area.c` — 0 предупреждений в новом/изменённом коде;
  baseline прежних 10 без изменений.
- Полные сборки: COOPNET=1 — OK, SHA256 `8df988b13cdf2ac866f60a648e6d4fd60e4f1ce71d7f0b157fba3c66fefa5ae3`;
  COOPNET=0 — OK, SHA256 `f0bc06d37e3bf0263ffc0e2612ff0b64e8875cf1916b0ecaca0e704e07a87612`.
- CBMC на `player_changed_level` не писался (бинарник недоступен в
  песочнице): код перенесён дословно из серверной ветки, изменился
  только вызывающий контекст; `npAny` по построению не может быть
  самим игроком (флаги sync-valid сброшены до поиска).

Известные ограничения после фазы 4 (осознанные, следующие фазы):
peer↔peer трафик на NS_P2P работает только после punch'а (gate фазы 2) —
первые LEVEL/AREA exchange'и между двумя не-хост пирами могут
подождать до 0.5 с ретрансмита request'а; socket-транспорт по-прежнему
не умеет клиент↔клиент (его send гейтит по типу) — удаляется в фазе 7
вместе с coopnet; авторитет хоста (сейв/моды/бан) — фаза 5.

## Фаза 5. Авторитет хоста: сейв, моды, кик/бан по Discord ID (выполнена)

- **Сейв-флаги — host authority** (`packet_save_set_flag.c`,
  `packet_save_remove_flag.c` переписаны): раньше пир broadcast'ил
  SET/REMOVE_FLAG всем пирами напрямую — любой пир писал флаги в чужие
  сейвы. Теперь клиент шлёт флаги только хосту
  (`network_host_local_index()`), хост применяет к своему буферу и
  ретранслирует всем остальным; клиент принимает флаги только от хоста
  (globalIndex 0), пакеты от других пиров отклоняются. Хост-свои
  изменения: локально + рассылка всем подключённым.
  `packet_save_file.c` уже был хост-направлен (фаза 4). Сейв между
  пирами не реплицируется — авторитет хоста; при будущей миграции
  хоста (фаза 8) сейв теряется, это задокументированный риск плана.
- **Моды — явный хост→джойнер unicast:** request'ы уже были
  хост-направлены, но выдача шла через `network_send_to(0, ...)`.
  В socket/coopnet транспорт игнорировал адрес (фактически
  broadcast), а в P2P-mesh пакет доходил до джойнера только через
  sRxAddr-fallback синхронного контекста приёма, reliable-ретраны из
  update-контекста терялись или уходили не тому пиру. Теперь
  `network_send_mod_list(toLocalIndex)` и
  `network_send_download(toLocalIndex, offset)` адресуют настоящий
  слот джойнера — reliable хранит его и ретраны корректны. Приём
  по-прежнему только от хоста (проверки фазы 4). Попутно: та же
  семантика unicast теперь и на socket/coopnet (socket всё равно
  шлёт broadcast-датаграмму транспортом).
- **Кик/бан по Discord ID:** per-packet бан-проверка в
  `packet_receive` удалена — endpoint/IP за NAT в P2P не является
  идентичностью. Проверка перенесена на хоста в `JOIN_REQUEST` по
  Discord ID из нового поля пакета (64 байта после имени игрока;
  у клиентов до фазы 5 поля нет — буфер нулевой, пустой ID бан не
  матчит). Ключ бан/ модератор-листов сменён с IP (`get_id_str`) на
  Discord ID во всех местах: `/ban`, `/permban`, `/moderator`
  (chat_commands), бан в `packet_command_mod`, moderator-grant в
  `packet_network_players`. `*_list_contains`: пустой ID и заглушка
  `"0"` (её возвращает `get_local_discord_id()` без Discord SDK)
  никогда не матчат — иначе одна запись `"0"` забанила бы всех
  игроков без Discord. Старые IP-записи в конфиге инертны: никогда
  не совпадут с Discord ID.
- **Lua sync:** request уже был хост-направлен в фазе 4;
  `SOFT_ASSERT(NT_SERVER)` в receive/`smlua_sync_table_send_all` —
  это и есть host-check (хост == NT_SERVER в P2P-модели), оставлен
  как есть. Data-plane `LUA_SYNC_TABLE` остаётся peer↔peer
  (как прочие sync-пакеты) — control-plane авторитетности это
  не касается.
- **`network_allow_mod_dev_mode`:** Socket-only заменён на
  `NS_P2P && NT_SERVER` (хост P2P-лобби).
- Попутно: в `ban_list.c`/`moderator_list.c` добавлен
  `#include <assert.h>` (был implicit declaration) и assert'ы
  после realloc в moderator_list по образцу ban_list.

Проверка фазы 5:

- `./tests/p2p/run.sh` — **ALL GREEN** (58/629/22/25/148/13).
- `-fanalyzer`: в список добавлены `ban_list.c`, `moderator_list.c` —
  по одному предупреждению realloc-store класса
  (`ban_list.c:32`, `moderator_list.c:49`), тот же FP-класс, что у
  baseline capabilities; логика аллокаций в фазе не менялась,
  просмотрена. Baseline вырос 10 → 12. `packet_save_*.c` в список не
  входят: тянут граф игровых заголовков и автономно не
  компилируются (как и `packet_save_file.c` до них) — их проверяют
  полные сборки.
- Полные сборки: COOPNET=1 — OK, SHA256 `c2aa13da80617b63331eff74102d6719cd68aa34cfb127ff6a9f10971b837dba`;
  COOPNET=0 — OK, SHA256 `ffd33f7f395dcacbc9e85cc725cbe2266ac22375bdd094f7f2735a2b2775d9ef`.
- Живые сценарии плана (пир добыл звезду → хост сохранил → третий
  пир увидел; мод-скачивание с потерей первого MOD_LIST; бан после
  смены IP) harness'ами не покрываются — нужна живая игра с двумя
  клиентами на машине пользователя. Маршрутизация и проверки
  просмотрены по коду; `send_to(0)` для ACK в reliable-слое
  по-прежнему работает через синхронный sRxAddr-контекст (ACK
  генерируется при приёме того же пакета) — осознанная хрупкость,
  не регрессия фазы 5.

## Фаза 6. UI / конфиг / CLI: только P2P (выполнена)

- **Makefile без CoopNet:** флаг `COOPNET` и вся его машинерия удалены
  (линковка `lib/coopnet/*`, `-DCOOPNET`, include-директория, mac-copy,
  RK3588-строка). `src/pc/network/socket` и `src/pc/network/coopnet`
  исключены из `SRC_DIRS` — транспорты ещё в дереве, но не в сборке
  (удаление файлов — фаза 7). Сборка теперь одна конфигурация;
  аргумент `COOPNET=...` для make стал безвредным no-op.
- **Платформенный сокет переехал:** `socket_linux.c`/`socket_windows.c`
  перенесены в `src/pc/network/p2p/` (P2P-транспорт на них опирается);
  заголовки `socket_linux.h`/`socket_windows.h`/`socket.h` пока остались
  в `socket/` (финальная чистка — фаза 7). Определение `gGetHostName`
  переехало из `socket.c` в `p2p.c`, декларация — из `socket.h` в
  `network.h`. `network.c` по-прежнему инклудит `socket/socket.h`
  только ради платформенного `SOCKET_ERROR`.
- **network.c:** `gNetworkSystem` по умолчанию — P2P;
  `network_set_system` принимает только `NS_P2P` (прочие — лог ошибки).
  Enum-значения `NS_SOCKET`/`NS_COOPNET` остаются до фазы 7.
- **Конфиг:** удалены `configNetworkSystem`, `configCoopNetIp/Port`,
  `configPassword`, `configDestId`, `configRulesVersion` и их ключи;
  добавлены `configP2pPort` (`p2p_port`, заменяет `configHostPort` —
  его ключ `coop_host_port` остался в старых конфигах и игнорируется)
  и `configP2pPublicIp` (`p2p_public_ip`). `configHideSocketWarning`
  переименован в `configHideNatWarning` (`hide_nat_warning`).
  Старые ключи в конфиге не роняют загрузку (парсер печатает
  `unknown option` и пропускает).
- **CLI:** удалены `--server/--client/--coopnet/--p2p` (последний —
  фазовый модификатор). Новые: `--p2p-host [PORT]`,
  `--p2p-join IP [PORT]` (принимает и полный инвайт `p2p:IP:PORT`),
  `--p2p-public-ip IP`. `pc_main.c` переписан под них.
- **UI хоста:** убраны выбор системы (Socket/CoopNet) и поле пароля;
  осталось поле порта (`configP2pPort`) + строка инвайта
  `p2p:<публичный IP>:<порт>` под ним (обновляется при правке порта;
  без `p2p_public_ip` показывает подсказку с портом).
  Предупреждение при хосте >1 игрока — `WARN_P2P_NAT` (файрвол +
  проброс UDP) вместо `WARN_SOCKET`; чекбокс «не показывать снова» —
  `configHideNatWarning`. Dev-mode чекбокс в host settings больше не
  гейтится системой (гейт — `network_allow_mod_dev_mode`, фаза 5).
- **UI джойна:** удалены панели `djui_panel_join` (выбор системы),
  `djui_panel_join_lobbies`, `djui_panel_join_private`,
  `djui_lobby_entry` и осиротевшая `djui_panel_rules`
  (отклонение от списка файлов плана: без лобби-панели у неё не было
  вызывающих). Главная кнопка JOIN и `djui_connect_menu_open` ведут
  сразу в direct-join: `network_set_system(NS_P2P)`, парсер принимает
  префикс `p2p:` у инвайта.
- **Discord-инвайты:** `get_lobby_id` P2P возвращает `"p2p"`,
  `get_lobby_secret` — `"p2p:<ip>:<port>"` (хост: `p2p_public_ip` или
  определённый LAN-IP через UDP-connect детект при bind; клиент:
  endpoint хоста). `discord_activity.c`: парс инвайта от правого края
  (работает и с `[ipv6]:port`), отложенный джойн по нему; CoopNet-ветки
  удалены.
- **Lang (EN/RU):** новые ключи `HOST.INVITE/INVITE_HINT`,
  `HOST_MESSAGE.WARN_P2P_NAT[_HIDE]`, `JOIN.JOIN_P2P`; удалены
  `HOST.COOPNET/DIRECT_CONNECTION/NETWORK_SYSTEM/PASSWORD`,
  `JOIN.JOIN_SOCKET/JOIN_DISCORD/PUBLIC_LOBBIES/PRIVATE_LOBBIES/DIRECT`,
  секция `[RULES]`. Секция `[LOBBIES]` оставлена: её
  `REFRESH/REFRESHING` переиспользуют панели модов и dynos. Остальные
  языки не тронуты — работает EN-fallback `djui_language.c`.
- Осталось на фазу 7 (осознанно): мёртвые `#ifdef COOPNET` в
  reconnect-логике network.c и smlua_misc_utils.c, lua-константа
  `NS_COOPNET` в автогене, enum-значения, сами файлы socket/coopnet.

Проверка фазы 6:

- `./tests/p2p/run.sh` — **ALL GREEN** (58/629/22/25/148/13;
  harness_p2p обновлён под переезд socket_linux.c и configP2pPort).
- `-fanalyzer` — baseline без изменений: 12 предупреждений, в p2p.c
  новых нет.
- `discord_activity.c` (в песочнице не собирается: DISCORD_SDK=0)
  проверен `-fsyntax-only` настоящей командой компиляции из make с
  `DISCORD_SDK=1` — чисто.
- Полная чистая сборка (конфигурация одна): EXIT=0, SHA256
  `6173623fbec9354f9254eb10f1d930a52c52b6f2bf311601ac1bbdf4949ccc5a`;
  предупреждений в затронутых файлах нет.
- `--help` бинаря показывает новые `--p2p-host/--p2p-join/--p2p-public-ip`.
- Живой UI/хост/джойн в песочнице проверить нельзя (нет дисплея) —
  на машине пользователя: хост из меню, инвайт в панели, джойн по
  инвайту в direct-join и по Discord.

## Фаза 7. Удаление старых транспортов (ядро; выполнена)

- **Файлы удалены из репозитория:** `src/pc/network/socket/`,
  `src/pc/network/coopnet/`, `lib/coopnet/` (17 бинарных/заголовочных
  файлов). Платформенные `socket_linux.{c,h}`/`socket_windows.{c,h}` и
  `socket.h` переехали в `src/pc/network/p2p/` (P2P-транспорт на них
  опирается; `socket.h` теперь только платформенный API —
  `gNetworkSystemSocket`/`gGetHostName` декларации оттуда убраны).
  Include'ы в `mario.c`, `chat.c`, `chat_commands.c`, `smlua_hooks.c`,
  `network_player.c`, `network.c`, `p2p.c` перенаправлены.
- **`network.h`:** из `NetworkSystemType` удалены `NS_SOCKET`/
  `NS_COOPNET` (остались `NS_P2P=0`, `NS_MAX=1`); из `NetworkSystem`
  удалено мёртвое поле `requireServerBroadcast` (+инициализатор в p2p).
- **`network.c`:** `network_set_system` — безусловный выбор P2P;
  переменная `sNetworkReconnectType` и coopnet-ветки reconnect удалены
  (reconnect всегда P2P; `gNetworkType` при shutdown сбрасывается
  безусловно — персистентного лобби больше нет); `network_update_coopnet`
  удалён.
- **`smlua_misc_utils.c`:** coopnet-ветки вырезаны; `get_coopnet_id()`
  (Lua API) сохранён и всегда возвращает `"-1"`.
- **Lua-константы перегенерированы** `autogen/convert_constants.py`
  (дифф — только NS-строки: `NS_P2P=0`, `NS_MAX=1`; синхронизированы
  `smlua_constants_autogen.c`, `docs/lua/constants.md`,
  `autogen/lua_definitions/constants.lua`).
- **Отклонение от плана (п.5): `headlessServer` НЕ удалён.** Посылка
  плана «headless больше нет» неверна: CLI `--headless` жив
  (`pc_main.c` пропускает выбор графического бэкенда), а поле
  ServerSettings прячет игрока хоста для выделенного сервера
  (`packet_player.c` не шлёт от него игрока, `obj_behaviors.c` не
  взаимодействует с ним). Удаление поля было бы регрессией
  выделенных серверов, проверка фазы 7 (`grep` по enum/транспортным
  символам) его не требует.

Проверка фазы 7 (ядро):

- `grep -rn "NS_SOCKET|NS_COOPNET|COOPNET|gNetworkServerAddr|requireServerBroadcast" src Makefile`
  — **пусто** (проверка из плана).
- `./tests/p2p/run.sh` — **ALL GREEN** (58/629/22/25/148/13).
- `-fanalyzer` — baseline без изменений: 12.
- Полная сборка: EXIT=0, SHA256
  `71fba852f5a4e11b7f6d91d600391ae62d26fcaebd2e4521ce2e364310f10d62`.
- Отдельным следующим коммитом — опциональный механический ренейминг
  `NT_SERVER/NT_CLIENT` → `NT_HOST/NT_PEER` и родственных имён
  (п.4 плана). CBMC в песочнице недоступен (бинарника нет) — проверка
  переименования: полная сборка + harness'ы + fanalyzer; значения
  enum'ов при ренейминге не меняются, проводной формат не затронут.

### Фаза 7 (п.4 плана, отдельным коммитом). Ренейминг ролей

Механическая замена идентификаторов (значения enum'ов и проводной
формат не меняются): `NT_SERVER` → `NT_HOST`, `NT_CLIENT` → `NT_PEER`,
`gNetworkPlayerServer` → `gNetworkPlayerHost`, `NPT_SERVER` → `NPT_HOST`,
`NPT_CLIENT` → `NPT_PEER` — по src/, include/, tests/p2p (включая
CBMC-модель mapping). Аудит токенов перед заменой: коллизий подстрок
нет, замена по границам слов. Lua-константы перегенерированы
(`NPT_HOST=2`, `NPT_PEER=3`; NT_* в автогене нет — enum живёт в
cliopts.h, не сканируется). `PACKET_DESTINATION_SERVER` уже был
`_HOST` с фазы 1. CBMC в песочнице недоступен — проверка:
полная чистая сборка EXIT=0 (SHA256
`062b664340bad686ca6dea545169d5553deba45463ca8a8da932b8456323bd32`),
harness ALL GREEN, fanalyzer 12 без изменений, дифф симметричен
(183+/183− по 46 файлам).

### Пост-фаза 7. CBMC установлен и модели доказаны

CBMC 6.11.0 наконец собран в песочнице из исходников (релизные
ассеты GitHub по-прежнему режет прокси; apt мёртв). Цепочка:
Distrotech-снапшоты m4 1.4.16 / flex 2.5.37 / bison 2.7.1 (с gnulib-
патчами под glibc 2.36: `_IO_ftrylockfile`/`_IO_IN_BACKUP`/
`_IO_ERR_SEEN`, SIGSTKSZ-константа; трюк с таймстемпами против
попыток регенерации autotools) → cmake 3.27.9 (bootstrap,
`-DCMAKE_USE_OPENSSL=OFF`) → CBMC (`-DWITH_JBMC=OFF`, `-Dsat_impl=cadical`
с ручной подкладкой tarball'а CaDiCaL в кэш ExternalProject — наш
cmake без OpenSSL не умеет https; `-Wno-error=register` под
старый flex). Рецепт: `tests/p2p/sandbox/build_cbmc_from_source.sh`.

Первый настоящий прогон моделей: `cbmc_mapping` — SUCCESS сразу,
две другие упали на артефактах самих моделей (писались вслепую в
фазе 0 и ни разу не исполнялись):

- `cbmc_packet_rw`: цикл memcpy при `length` до 2999 не влезает в
  `--unwind 20` — падал unwinding assertion, не свойство границ.
  Модель переписана на один символический индекс `i < length`
  (покрывает все длины и позиции; guard-assert'ы вне цикла и так
  доказывали диапазон для любого `length`).
- `cbmc_reliable_list`: CBMC допускает для nondet-`_Bool`
  представление байтом 0x80, а `alive[]` каноническое 0/1 — прямое
  `==` bool'ов давало ложный контрпример. Добавлен
  `__CPROVER_assume(keep == 0 || keep == 1)` (в настоящем C `_Bool`
  иного не хранит).

Продакшн-код не тронут: `src/` в этом коммите не меняется, gcc-
харнессы были зелёны до и после. Итог: `./tests/p2p/run.sh` —
**ALL GREEN, включая CBMC 3/3 VERIFICATION SUCCESSFUL** (секция
раньше всегда была SKIP).

### Фаза 8. Миграция хоста

Дизайн: при смерти хоста пир больше не завершает сессию
(`network_player_disconnected` у пира: дроп + election-hook
`network_host_migration_on_host_lost`). Выборы — наименьший
connected globalIndex (включая себя); промоутится только кандидат.
Победитель: `NT_HOST`, новый sessionToken (`p2p_promote_to_host`),
персистит свой `gSaveBuffer` (`save_file_do_save`), шлёт надёжный
broadcast `PACKET_HOST_MIGRATION(newHostGlobal u8, epoch u32,
newToken u64, identity...)`. Приём: отправитель обязан быть
заявляемым хостом; порядок предпочтения — сначала epoch, при равной —
меньший global (полный порядок ⇒ сходимость при любом порядке
доставки, проигравший самопромоутившийся пир шагает вниз в
`NT_PEER`); `p2p_accept_new_host(local, token)` привязывает
транспорт к слоту нового хоста (endpoint'ы/punched не сбрасываются).
Identity-поля (как PEER_JOINED) позволяют создать запись нового
хоста, если список игроков разошёлся с анонсом. Сейв отдельным
пакетом не едет: буферы сходятся ретрансляцией фазы 5, откат —
окно «хост применил, но не успел разослать». Проверки «отправитель —
хост» обобщены на `network_host_global_index()` (бывший global 0
после миграции — обычный пир, кикабелен).

Сопутствующие фиксы (нашлись при доводке harness'а):

- `network_player_connected`: единая формула раскладки слотов
  (`network_local_index_from_global`) для всех ролей. Старая ветка
  `NT_HOST → local=global` у промоутившегося хоста клала новые
  записи не в те слоты (peer-раскладка создана до промоушена).
  Для основателя (global 0) формула = identity, поведение не
  меняется.
- `packet_join`: JOIN теперь несёт `hostGlobal` (поздний джойн
  после миграции); приём создаёт LOCAL раньше HOST-записи;
  назначение global у промоутившегося хоста — used-scan по
  global'ам + инверсия transport-слота, а не скан свободных слотов.
- `packet_network_players`: скип `save_id` только для текущего
  хоста (был хардкод `globalIndex != 0`).
- `network_utils`: убран спец-кейс `global 0 → slot 1` (покрыт
  общей формулой).
- `p2p.c`: энтропия sessionToken — `srand(time ^ адрес-ASLR)`;
  голый `srand(time(NULL))` давал одинаковые токены процессам,
  стартовавшим в одну секунду (промоушн не ротировал токен).

Тесты: `harness_host_migration` (3 процесса: хост + 2 пира,
настоящие `network_player/utils/packet_*` + `p2p.c`; хост
«умирает» молчанием; проверяет детерминированные выборы при обоих
порядках детекта — дети переexec'аются ради честного ASLR) —
**37 checks PASS**; CBMC `cbmc_host_election` — сходимость выборов
в любом порядке анонсов — **VERIFICATION SUCCESSFUL**. Итог по
`run.sh`: 7 harness'ов (58/629/22/25/148/13/37), CBMC **4/4**,
fanalyzer **12** без изменений. Полная сборка в песочнице не
гонялась (sysroot + baserom не пережили снапшот — восстанавливать
по рецепту выше); живой 3-процесный прогон — на машине пользователя.

Известные ограничения: partition даёт временно двух хостов
(слияние разрешает порядок epoch>global); invite со старым
адресом хоста мёртв — после миграции нужен новый invite от
нового хоста (его `get_lobby_secret` уже отдаёт свой IP:порт).

## Windows x64 кросс-сборка (zig) — рецепт и грабли

Рабочая команда (скомпилирован и проверен v4):

    PATH=/tmp/winx/bin:$PATH make WINDOWS_BUILD=1 CROSS=x86_64-w64-mingw32- \
      DISCORD_SDK=0 UPDATER=0 ICON=0 EXTRA_CFLAGS=-DSDL_MAIN_HANDLED \
      OBJDUMP=objdump TARGET_ARCH=x86_64 -j2

- Тулчейн: zig 0.17.1 (pip ziglang) + обёртки mingw32 в /tmp/winx/bin поверх
  zig cc (режут -T windows.ld; -fsyntax-only -> полная компиляция во врем. .o;
  на линковку добавляют -lcomdlg32 -l:libiob.a и первым /tmp/winx/lib/memoverride.o).
  Статические либы в /tmp/winx/lib: libz.a, libglew32.a, libSDL2.a(+main),
  libd3dcompiler.a, libcomdlg32.a, libiob.a, memoverride.o (скалярные mem/str замены).
  hexdump в PATH — шим tests/p2p/sandbox/hexdump-shim.py (поддерживает только
  Makefile-вызов -v -e '1/1 "0x%X,"').

ГРАБЛИ 1: TARGET_ARCH=x86_64 ОБЯЗАТЕЛЕН. По умолчанию Makefile ставит
TARGET_ARCH=native — zig собирает рантайм-библиотеки (compiler_rt, libunwind)
под native CPU собирающей машины (AVX512) -> на обычном Windows 10 процесс
падает ещё до main: 0xC000001d (illegal instruction). Значение "x86-64" zig
отвергает (unknown CPU 'x86') — только "x86_64". Проверка post-build:
capstone-скан по .pdata — 0 инструкций с ymm/zmm (31427 функций).

ГРАБЛИ 2 (краш v3): pattern-rule %.inc.c генерирует через hexdump. Если при
первой сборке hexdump отсутствовал/падал, остаётся ПУСТОЙ .inc.c, который
make больше никогда не перегенерирует (новее исходного бинаря). Для ctl это
дало: gSoundDataADSR размера 0 в .bss -> заголовок CTL читался из соседней
таблицы TBL -> мусорные банки -> AV в patch_audio_bank (чтение drum/instrument
по относительному указателю) через несколько секунд после старта.
Диагностика после смерти: find build -name "*.inc.c" -empty + nm -S sound_data.o
(gSoundDataADSR обязан быть D размером 0x2f580). Плюс ловушка GNU make:
удаление intermediate .inc.c НЕ перегенерирует его, если .o новее бинаря —
генерировать вручную шимом и touch, либо удалять и .o.

Верификация v4: офлайн-симуляция bank_load+patch_audio_bank по всем 45 банкам
CTL — все смещения внутри alloc; embedded CTL в exe байт-в-байт == файлу;
AVX-скан чист. Версии: v1 5dcf02f (AVX512), v2 cbccc64 (AVX512),
v3 04400d7 (пустой ctl -> краш в patch_audio_bank), v4 bfe7074 (фикс).

## Фаза 9. NAT-детект, резерв через хоста, релей, invite UX (коммит d3c0680)

- `src/pc/network/p2p/natdetect.{h,c}`: STUN (RFC 5389) проба на главном
  сокете — ВАЖНО: только `MSG_PEEK`, потребляется только свой ответ по
  transaction ID (первая версия без PEEK ела игровые JOIN/PUNCH — harness_p2p
  падал 13/6, после фикса PASS 13/13). Классификация PUBLIC/FORWARDED/MAPPED/
  IPV6/CGNAT (CGNAT = mapped в 100.64/10, 10/8, 172.16/12, 192.168/16),
  UPnP IGD за гейтом `allowUpnp` (конфиг `p2p_upnp`).
- Конверты в `p2p.c`: relay `0xF2`, через хоста `0xFE` (включается после
  120 кадров без punch). Relay-протокол: `[room u32 LE][type]`, типы
  JOIN_ROOM=1 ASSIGN=2 DATA=3 FROM=4; room = djb2-хеш кода (`p2p_room_hash`,
  обязан совпадать с релеем).
- `tools/p2p_relay.c` — standalone-релей (в `tools/Makefile` добавлен,
  `p2p_relay_LDFLAGS=-lws2_32` на Windows, `-std=gnu99`).
- Тест natdetect: `tests/p2p/harness_natdetect.c` (был /tmp/nattest, 12/12).
  Relay-тест: python (комнаты/слоты/broadcast/изоляция) — ALL OK.
- Windows v5 собиралась восстановленным тулчейном: pip ziglang 0.17.1,
  `/tmp/winx` пересобран (SDL 2.30.11 cmake cross, GLEW — дедуп повторных
  определений `__glew*` в сгенерированном glew.c, zlib с CC=обёртка).
  sdl2-config --cflags ОБЯЗАН содержать и `-I.../include` (для `<SDL2/SDL.h>`
  из dynos.h), и `-I.../include/SDL2`. Обёртка линковки добавляет
  `-L/tmp/winx/lib` (без него `-l:libiob.a` не находится вне корня).
