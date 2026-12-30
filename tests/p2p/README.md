# tests/p2p — harness'ы фазы 0 миграции на P2P

Автономные тесты настоящего сетевого кода игры (`src/pc/network/**`)
без сборки всей игры: тяжёлые заголовки подменены стабами
(`stubs/`), внешние символы стабятся в `harness_common.c`
(фейковые часы, перехват `network_send_to` / `packet_process`,
мини-hmap для `sync_object.c`).

## Запуск

```sh
./tests/p2p/run.sh             # gcc ASan/UBSan harness'ы + CBMC (если есть бинарь)
./tests/p2p/run.sh --fanalyzer # gcc -fanalyzer baseline -> fanalyzer_baseline.txt
./tests/p2p/cbmc/fetch_cbmc.sh # скачать CBMC в tests/p2p/cbmc/bin/ (gitignored)
```

Нужен gcc (проверено на 12.2). Все зависимости от SDL/ROM нет.

## Файлы

| Файл | Что проверяет |
|---|---|
| `harness_packet_rw.c` | `packet_read_write.c`: round-trip всех типов, границы `PACKET_LENGTH=3000`, хэш, duplicate, ordered-заголовок |
| `harness_reliable.c` | `packet_reliable.c`: remember/ACK/resend, исчерпание попыток, forget_* |
| `harness_reliable_bug.c` | **xfail**: баг `network_forget_all_reliable` (удаляет head) |
| `harness_ordered.c` | `packet_ordered.c`: переупорядочивание, дубли, timeout-clear |
| `harness_ordered_oob.c` | **xfail**: OOB при `globalId == MAX_PLAYERS` |
| `harness_mapping.c` | `network_utils.c`: биекция local<->global для всех self=0..15 |
| `harness_sync_id.c` | `sync_object.c`: блоки syncId по 4096 на игрока |
| `harness_common.{c,h}` | стаб-рантайм: глобалы, часы, перехват отправки/обработки, hmap |
| `stubs/` | минимальные замены игровых заголовков (types.h, area.h, debuglog.h, misc.h, ...) |
| `cbmc/cbmc_packet_rw.c` | CBMC: границы буфера пакетов (модель guard-логики) |
| `cbmc/cbmc_mapping.c` | CBMC: биекция маппинга индексов |
| `cbmc/cbmc_reliable_list.c` | CBMC: контрпример бага forget_all |
| `cbmc/fetch_cbmc.sh` | скачать CBMC с GitHub releases в `cbmc/bin/` |
| `fanalyzer_baseline.txt` | baseline `-fanalyzer` (генерируется `--fanalyzer`) |
| `BASELINE.md` | отчёт фазы 0: что зелёно, известные баги, пробелы песочницы |

## Семантика xfail

`*_bug.c` / `*_oob.c` фиксируют известные баги текущего кода.
run.sh ожидает их **падение**; если бинарник вдруг зазеленеет (баг
исправили) — run.sh падает с XPASS и просит перенести проверки
в основной harness. Это намеренно: фиксы фаз 1–3 должны явно
обновлять тесты.

## Подробности

- План миграции: `docs/p2p_plan.md` (фаза 0 — §3, проверка — §4).
- Отчёт и список найденных багов: `BASELINE.md` в этой папке.
- `-fno-sanitize=alignment` в run.sh — осознанно: в игре есть
  невыровненный u16 store (`packet_set_ordered_data`), UBSan-alignment
  по нему задокументирован в BASELINE.md #4, остальные санитайзеры полные.
