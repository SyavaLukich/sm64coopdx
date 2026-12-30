#!/bin/sh
# build_sandbox.sh — собрать игру в песочнице без системных SDL2/Mesa.
#
# Требует заранее подготовленный sysroot (см. BASELINE.md, раздел
# «Полная сборка»): SM64_SYSROOT (по умолчанию /home/user/sm64-sysroot)
# с распакованными .deb SDL2/etc, заголовками curl/GLES2/KHR,
# fake sdl2-config + hexdump-shim в bin/ и stub-библиотеками.
# ROM baserom.us.z64 должен лежать в корне репозитория.
#
# Использование:
#   tests/p2p/sandbox/build_sandbox.sh [make-аргументы...]
#   tests/p2p/sandbox/build_sandbox.sh COOPNET=0
set -eu

cd "$(dirname "$0")/../../.." || exit 1

SYSROOT=${SM64_SYSROOT:-/home/user/sm64-sysroot}
LIBDIR=$SYSROOT/usr/lib/x86_64-linux-gnu

export PATH="$SYSROOT/bin:$PATH"
export CPATH="$SYSROOT/usr/include:/usr/local/include/node"
export LIBRARY_PATH="$LIBDIR"
export LD_LIBRARY_PATH="$LIBDIR"

# DISCORD_SDK=0/UPDATER=0/ICON=0 — чтобы не тянуть опциональные зависимости
# (discord-rpc, updater-бинарь, ImageMagick); на саму проверку компиляции
# сетевого кода это не влияет. COOPNET задаётся через аргументы (default 1).
exec make -j2 DISCORD_SDK=0 UPDATER=0 ICON=0 "$@"
