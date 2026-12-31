#!/bin/sh
# Собирает CBMC 6.11.0 из исходников в песочнице без apt и без
# релизных ассетов GitHub (прокси режет release-assets.*).
#
# Цепочка: m4 -> flex -> bison (Distrotech-снапшоты тарболов с
# готовыми configure/parse.c) -> cmake 3.27.9 (bootstrap) ->
# CBMC (sat_impl=cadical). Все бинарники кладутся в $TOOLS
# (по умолчанию /tmp/tools), CBMC дополнительно — в
# tests/p2p/cbmc/bin/cbmc (gitignored; run.sh подхватит сам).
#
# Особенности, без которых не собирается:
# - gnulib 2013-го года чинится под glibc 2.36 (_IO_ftrylockfile и
#   _IO_IN_BACKUP/_IO_ERR_SEEN убраны из публичных заголовков,
#   SIGSTKSZ стал sysconf-вызовом);
# - трюк с таймстемпами: исходники в 2020, сгенерированные файлы
#   (configure, Makefile.in, parse.c...) в 2021 — иначе make ломится
#   в регенерацию через отсутствующие aclocal/autoheader/help2man;
# - cmake без OpenSSL (-DCMAKE_USE_OPENSSL=OFF) не умеет https в
#   ExternalProject, поэтому tarball CaDiCaL кладётся в кэш вручную
#   системным curl (sha256 сверяется с ожидаемым в CBMC);
# - старый flex генерирует lexers с `register` — для C++17 нужен
#   -Wno-error=register.
#
# На обычной машине не нужен: ./tests/p2p/cbmc/fetch_cbmc.sh.
set -eu

TOOLS="${TOOLS:-/tmp/tools}"
JOBS="${JOBS:-2}"
WORK="${WORK:-/tmp}"
REPO_ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
export PATH="$TOOLS/bin:$PATH"
mkdir -p "$TOOLS/bin"

# Градированные таймстемпы: все файлы в 2020, исключения — в 2021.
# $1 — каталог, $2... — имена исключений (сгенерированные файлы).
age_tree() {
    dir="$1"; shift
    excl=""
    for e in "$@"; do excl="$excl ! -name $e"; done
    # shellcheck disable=SC2086
    find "$dir" -type f ! -name '*.in' ! -name configure ! -name aclocal.m4 \
        ! -name config.hin ! -name config.in.h ! -name ltmain.sh \
        ! -name 'stamp-*' $excl -exec touch -d '2020-01-01' {} +
    # shellcheck disable=SC2086
    find "$dir" \( -name '*.in' -o -name configure -o -name aclocal.m4 \
        -o -name config.hin -o -name config.in.h -o -name ltmain.sh \
        -o -name 'stamp-*' $excl \) -exec touch -d '2021-01-01' {} +
}

echo "=== m4 (Distrotech, 1.4.16) ==="
[ -d "$WORK/dt-m4" ] || git clone --depth 1 https://github.com/Distrotech/m4 "$WORK/dt-m4"
python3 - "$WORK/dt-m4/lib" <<'PYEOF'
import pathlib, sys
lib = pathlib.Path(sys.argv[1])
# glibc >= 2.28: _IO_ftrylockfile убран; ветка GNU libc выбирается по __GNU_LIBRARY__.
for name in ("fflush.c", "fpurge.c", "freadahead.c", "freading.c", "fseeko.c"):
    p = lib / name
    if not p.exists():
        continue
    s = p.read_text()
    orig = s
    s = s.replace("#if defined _IO_ftrylockfile || __GNU_LIBRARY__ == 1",
                  "#if defined __GNU_LIBRARY__ /* glibc */")
    s = s.replace("# if defined _IO_ftrylockfile || __GNU_LIBRARY__ == 1",
                  "# if defined __GNU_LIBRARY__ /* glibc */")
    if "_IO_IN_BACKUP" in s and "define _IO_IN_BACKUP" not in s:
        s = s.replace('#include "stdio-impl.h"\n',
                      '#include "stdio-impl.h"\n'
                      '\n/* glibc >= 2.28 removed _IO_IN_BACKUP from public headers;\n'
                      ' * the flag value is stable ABI (libio.h: 0x100). */\n'
                      '#ifndef _IO_IN_BACKUP\n# define _IO_IN_BACKUP 0x100\n#endif\n', 1)
    if s != orig:
        p.write_text(s)
# glibc >= 2.34: SIGSTKSZ — sysconf(), непригоден в #if и размерах массивов.
p = lib / "c-stack.c"
s = p.read_text()
old = """#ifndef SIGSTKSZ
# define SIGSTKSZ 16384
#elif HAVE_LIBSIGSEGV && SIGSTKSZ < 16384
/* libsigsegv 2.6 through 2.8 have a bug where some architectures use
   more than the Linux default of an 8k alternate stack when deciding
   if a fault was caused by stack overflow.  */
# undef SIGSTKSZ
# define SIGSTKSZ 16384
#endif
"""
new = """/* glibc >= 2.34 defines SIGSTKSZ as a sysconf() call, unusable in #if
 * expressions and static array sizes. Force a constant stack size
 * (local sandbox build fix for old gnulib c-stack.c). */
#undef SIGSTKSZ
#define SIGSTKSZ 16384
"""
if old in s:
    p.write_text(s.replace(old, new))
PYEOF
age_tree "$WORK/dt-m4"
( cd "$WORK/dt-m4" && ./configure --prefix="$TOOLS" -q && make -j"$JOBS" -s && make -s install )
"$TOOLS/bin/m4" --version | head -1

echo "=== flex (Distrotech, 2.5.37) ==="
[ -d "$WORK/dt-flex" ] || git clone --depth 1 https://github.com/Distrotech/flex "$WORK/dt-flex"
age_tree "$WORK/dt-flex" parse.c scan.c yylex.c
( cd "$WORK/dt-flex" && ./configure --prefix="$TOOLS" -q && make -j"$JOBS" -s && make -s install )
"$TOOLS/bin/flex" --version

echo "=== bison (Distrotech, 2.7.1) ==="
[ -d "$WORK/dt-bison" ] || git clone --depth 1 https://github.com/Distrotech/bison "$WORK/dt-bison"
python3 - "$WORK/dt-bison/lib" <<'PYEOF'
import pathlib, sys
lib = pathlib.Path(sys.argv[1])
p = lib / "fseterr.c"
s = p.read_text()
old = "#if defined _IO_ftrylockfile || __GNU_LIBRARY__ == 1 /* GNU libc, BeOS, Haiku, Linux libc5 */"
if old in s:
    s = s.replace(old, "#if defined __GNU_LIBRARY__ /* GNU libc (glibc>=2.28 dropped _IO_ftrylockfile) */")
    anchor = '#include "fseterr.h"\n'
    s = s.replace(anchor, anchor + """
/* glibc >= 2.28 removed _IO_ERR_SEEN from public headers; the flag
 * value is stable ABI (libio.h: 0x20). */
#ifndef _IO_ERR_SEEN
# define _IO_ERR_SEEN 0x20
#endif
""", 1)
    p.write_text(s)
PYEOF
age_tree "$WORK/dt-bison" parse-gram.c scan-code.c scan-gram.c scan-skel.c gettext.h
# man-страницам нужен help2man, которого нет, — уводим их в будущее.
find "$WORK/dt-bison" -name '*.1' -exec touch -d '2022-01-01' {} +
( cd "$WORK/dt-bison" && ./configure --prefix="$TOOLS" -q && make -j"$JOBS" -s && make -s install )
"$TOOLS/bin/bison" --version | head -1

echo "=== cmake 3.27.9 (bootstrap) ==="
if [ ! -x "$TOOLS/bin/cmake" ]; then
    [ -f "$WORK/cmake-3.27.9.tar.gz" ] || \
        curl -sL -o "$WORK/cmake-3.27.9.tar.gz" \
            https://codeload.github.com/Kitware/CMake/tar.gz/refs/tags/v3.27.9
    rm -rf "$WORK/CMake-3.27.9"
    tar xzf "$WORK/cmake-3.27.9.tar.gz" -C "$WORK"
    ( cd "$WORK/CMake-3.27.9" && \
        MAKEFLAGS=-j"$JOBS" ./bootstrap --prefix="$TOOLS" -- -DCMAKE_USE_OPENSSL=OFF \
        && make -j"$JOBS" -s && make -s install )
fi
"$TOOLS/bin/cmake" --version | head -1

echo "=== CBMC 6.11.0 (sat_impl=cadical) ==="
[ -d "$WORK/cbmc-src" ] || \
    git clone --depth 1 --branch cbmc-6.11.0 https://github.com/diffblue/cbmc "$WORK/cbmc-src"
BUILD="$WORK/cbmc-build"
# Кастомный cmake без OpenSSL не умеет https — кладём tarball CaDiCaL
# в кэш ExternalProject заранее (sha256 из src/solvers/CMakeLists.txt CBMC).
DLCACHE="$BUILD/cadical-download/cadical-download-prefix/src"
mkdir -p "$DLCACHE"
if [ ! -f "$DLCACHE/rel-3.0.0.tar.gz" ]; then
    curl -sL -o "$DLCACHE/rel-3.0.0.tar.gz" \
        https://codeload.github.com/arminbiere/cadical/tar.gz/refs/tags/rel-3.0.0
fi
echo "282b1c9422fde8631cb721b86450ae94df4e8de0545c17a69a301aaa4bf92fcf  $DLCACHE/rel-3.0.0.tar.gz" | sha256sum -c -
cmake -S "$WORK/cbmc-src" -B "$BUILD" -DWITH_JBMC=OFF -Dsat_impl=cadical \
    -DCMAKE_CXX_FLAGS="-Wno-error=register"
cmake --build "$BUILD" --target cbmc -j"$JOBS"

mkdir -p "$REPO_ROOT/tests/p2p/cbmc/bin"
cp "$BUILD/bin/cbmc" "$REPO_ROOT/tests/p2p/cbmc/bin/cbmc"
"$REPO_ROOT/tests/p2p/cbmc/bin/cbmc" --version | head -1
echo "Готово. Проверка: ./tests/p2p/run.sh"
