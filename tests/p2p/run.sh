#!/bin/sh
# tests/p2p/run.sh — harness'ы фазы 0 плана P2P (docs/p2p_plan.md).
#
# Что делает:
#   1. Собирает harness'ы из настоящих сетевых .c файлов с ASan/UBSan
#      (стабные заголовки в tests/p2p/stubs/ подменяют тяжёлые игровые).
#   2. Запускает их; xfail-бинарники (harness_reliable_bug,
#      harness_ordered_oob) фиксируют известные баги текущего кода:
#      их падение — ожидаемо, а "внезапный" проход — повод перенести
#      проверки в основные harness'ы.
#   3. Если найден CBMC (PATH или tests/p2p/cbmc/bin/cbmc) — прогоняет
#      модели из tests/p2p/cbmc/. Нет CBMC — секция пропускается.
#
# Режимы:
#   ./tests/p2p/run.sh              — полный прогон (gcc-harness'ы + CBMC если есть)
#   ./tests/p2p/run.sh --fanalyzer  — gcc -fanalyzer по сетевым файлам,
#                                     вывод пишется в fanalyzer_baseline.txt
set -u

cd "$(dirname "$0")/../.." || exit 1

CC=${CC:-gcc}
BUILD=tests/p2p/build
STUBS=tests/p2p/stubs
COMMON=tests/p2p/harness_common.c
RW=src/pc/network/packets/packet_read_write.c
REL=src/pc/network/packets/packet_reliable.c
ORD=src/pc/network/packets/packet_ordered.c
MAP=src/pc/network/network_utils.c
SYN=src/pc/network/sync_object.c

INCLUDES="-I$STUBS -Iinclude -Isrc -I."
# -fno-sanitize=alignment: в существующем коде есть невыровненные доступы
# (packet_set_ordered_data пишет u16 по buffer[8] — UBSan alignment ругается).
# Это зафиксированный baseline-UB (см. BASELINE.md), на x86/ARM32 в игре работает;
# остальные санитайзеры остаются включёнными полностью.
CFLAGS="-std=gnu11 -g -O1 -Wall -Wextra -Wno-unused-parameter $INCLUDES -fsanitize=address,undefined -fno-sanitize=alignment -fno-sanitize-recover=all"
LIBS="-lm"

export ASAN_OPTIONS="detect_leaks=1:abort_on_error=1"
export UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1"

FAILURES=0

build_and_run() {
    name=$1; shift
    bin="$BUILD/$name"
    echo "== build $name =="
    if ! $CC $CFLAGS "$@" $LIBS -o "$bin"; then
        echo "BUILD FAIL: $name"
        FAILURES=$((FAILURES + 1))
        return
    fi
    echo "== run $name =="
    if "$bin"; then
        echo "PASS: $name"
    else
        echo "FAIL: $name (exit $?)"
        FAILURES=$((FAILURES + 1))
    fi
}

build_and_run_xfail() {
    name=$1; shift
    bin="$BUILD/$name"
    echo "== build $name (xfail) =="
    if ! $CC $CFLAGS "$@" $LIBS -o "$bin"; then
        echo "BUILD FAIL: $name"
        FAILURES=$((FAILURES + 1))
        return
    fi
    echo "== run $name (xfail: падение ожидаемо, см. комментарий в .c) =="
    if "$bin"; then
        echo "XPASS: $name — баг, похоже, исправлен! Перенесите проверки в основной harness."
        FAILURES=$((FAILURES + 1))
    else
        echo "XFAIL (expected): $name"
    fi
}

run_fanalyzer() {
    out=tests/p2p/fanalyzer_baseline.txt
    echo "== gcc -fanalyzer baseline -> $out =="
    {
        echo "# gcc -fanalyzer baseline (фаза 0). Сгенерировано tests/p2p/run.sh --fanalyzer"
        echo "# $( $CC --version | head -1 )"
        echo "# Файлы: packet_read_write.c packet_reliable.c packet_ordered.c network_utils.c sync_object.c"
        echo "# Предупреждения существующего кода — НЕ чинятся в фазе 0, это baseline для следующих фаз."
        for f in "$RW" "$REL" "$ORD" "$MAP" "$SYN"; do
            echo ""
            echo "### $f"
            $CC -std=gnu11 -O1 -Wall -Wextra -Wno-unused-parameter -fanalyzer $INCLUDES -c "$f" -o /dev/null 2>&1
            echo "### exit=$? $f"
        done
    } > "$out"
    echo "warnings lines: $(grep -c 'warning:' "$out")"
    head -40 "$out"
}

run_cbmc() {
    cbmc_bin=""
    if command -v cbmc >/dev/null 2>&1; then
        cbmc_bin=cbmc
    elif [ -x tests/p2p/cbmc/bin/cbmc ]; then
        cbmc_bin=tests/p2p/cbmc/bin/cbmc
    fi
    if [ -z "$cbmc_bin" ]; then
        echo "== CBMC: SKIP (бинарник не найден; ./tests/p2p/cbmc/fetch_cbmc.sh) =="
        return
    fi
    echo "== CBMC: $cbmc_bin ($($cbmc_bin --version | head -1)) =="
    # cbmc_mapping / cbmc_packet_rw — инварианты должны ДОКАЗАТЬСЯ.
    # cbmc_reliable_list — модель бага forget_all: ожидается контрпример.
    for spec in "cbmc_mapping:ok" "cbmc_packet_rw:ok" "cbmc_reliable_list:counterexample"; do
        model=${spec%%:*}; expect=${spec##*:}
        echo "-- $model (expect: $expect) --"
        out=$("$cbmc_bin" "tests/p2p/cbmc/$model.c" --bounds-check --pointer-check --unwind 20 2>&1)
        echo "$out" | tail -5
        if [ "$expect" = "ok" ]; then
            case "$out" in
                *"VERIFICATION SUCCESSFUL"*) echo "CBMC PASS: $model" ;;
                *) echo "CBMC FAIL: $model"; FAILURES=$((FAILURES + 1)) ;;
            esac
        else
            case "$out" in
                *"VERIFICATION FAILED"*) echo "CBMC XFAIL (expected counterexample): $model" ;;
                *"VERIFICATION SUCCESSFUL"*) echo "CBMC XPASS: $model — модель больше не находит баг"; FAILURES=$((FAILURES + 1)) ;;
                *) echo "CBMC ERROR: $model"; FAILURES=$((FAILURES + 1)) ;;
            esac
        fi
    done
}

mkdir -p "$BUILD"

if [ "${1:-}" = "--fanalyzer" ]; then
    run_fanalyzer
    exit 0
fi

echo "== toolchain: $( $CC --version | head -1 ) =="

build_and_run harness_packet_rw tests/p2p/harness_packet_rw.c "$COMMON" "$RW"
build_and_run harness_mapping   tests/p2p/harness_mapping.c   "$COMMON" "$MAP"
build_and_run harness_reliable  tests/p2p/harness_reliable.c  "$COMMON" "$REL" "$RW"
build_and_run harness_ordered   tests/p2p/harness_ordered.c   "$COMMON" "$ORD"
build_and_run harness_sync_id   tests/p2p/harness_sync_id.c   "$COMMON" "$SYN"
build_and_run_xfail harness_reliable_bug  tests/p2p/harness_reliable_bug.c  "$COMMON" "$REL" "$RW"
build_and_run_xfail harness_ordered_oob   tests/p2p/harness_ordered_oob.c   "$COMMON" "$ORD"

run_cbmc

echo ""
if [ "$FAILURES" -eq 0 ]; then
    echo "ALL GREEN (включая ожидаемые падения xfail)"
    exit 0
else
    echo "FAILURES: $FAILURES"
    exit 1
fi
