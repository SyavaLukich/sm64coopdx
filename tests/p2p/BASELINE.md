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

## XFAIL — подтверждённые баги текущего кода (падение ожидаемо)

1. **`network_forget_all_reliable` удаляет не те узлы** (`packet_reliable.c:47-61`):
   цикл всегда вызывает `remove_node_from_list(head)`, а не `(node)`.
   При смеси keepSending/обычных пакетов keepSending-пакет теряется,
   а обычный остаётся. Воспроизведено: `harness_reliable_bug` —
   после forget_all выживает seq=3 вместо keepSending seq=1.
   Та же семантика смоделирована в `cbmc/cbmc_reliable_list.c`
   (контрпример при keep={T,F,F}). Фикс — фаза 3 плана (mesh disconnect-cleanup).
2. **OOB в ordered-таблице при `globalId == MAX_PLAYERS`** (`packet_ordered.c:125`,
   проверка `> MAX_PLAYERS` в add/clear/clear_table пропускает 16):
   UBSan — `index 16 out of bounds for type 'OrderedPacketTable *[16]'`.
   Воспроизведено: `harness_ordered_oob`. Фикс — фаза 3 (`>= MAX_PLAYERS`).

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

## Что НЕ получилось в песочнице (честные пробелы фазы 0)

- **Полная сборка игры (`make`) невозможна**: SDL2 отсутствует
  (`./data/dynos.h:13: fatal error: SDL2/SDL.h`), ROM также нет.
  `apt-get` недоступен (прокси пускает только github/pypi/npm).
  Попытка `make -j4` (16 с): инструменты собрались, упала на SDL2-заголовках.
  Baseline полной сборки — на машине с SDL2 + ROM (команды `COOPNET=1` и `=0` из плана).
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
- [ ] Базовая сборка `make` (COOPNET=1/0) — **в песочнице недоступна (нет SDL2/ROM)**, шаг: на машине пользователя.

Следующая фаза по плану: фаза 1 — убрать серверный релей
(`network.c:319,384`, `packet.c:206,224`), транспорты пока старые.
Открытые вопросы к фазе 2 (invite-формат, STUN, совместимость) — план §5.5.
