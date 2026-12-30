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
