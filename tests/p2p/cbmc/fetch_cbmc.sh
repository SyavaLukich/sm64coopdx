#!/bin/sh
# fetch_cbmc.sh — скачать CBMC с GitHub releases в tests/p2p/cbmc/bin/
# (бинарник в git не коммитится, см. .gitignore).
#
# Использование:  ./tests/p2p/cbmc/fetch_cbmc.sh [версия, напр. cbmc-6.11.0]
# Без аргумента берётся latest через api.github.com.
#
# Известное ограничение песочницы Arena: прокси разрешает github.com и
# api.github.com, но режет release-assets.githubusercontent.com
# (curl: SSL_ERROR_SYSCALL), поэтому в песочнице скрипт может упасть
# на загрузке ассета — на обычной машине работает.
set -eu

cd "$(dirname "$0")"
DEST="$PWD/bin"
mkdir -p "$DEST"

if [ -x "$DEST/cbmc" ]; then
    echo "cbmc уже есть: $DEST/cbmc"
    "$DEST/cbmc" --version | head -1
    exit 0
fi

TAG=${1:-}
if [ -z "$TAG" ]; then
    TAG=$(curl -sL "https://api.github.com/repos/diffblue/cbmc/releases/latest" \
        | python3 -c "import sys, json; print(json.load(sys.stdin)['tag_name'])")
fi
echo "CBMC release: $TAG"

# Предпочитаем ubuntu-22.04 deb (glibc 2.35 — работает и на старых дистрах),
# затем ubuntu-24.04, затем arm64.
for asset in "ubuntu-22.04-${TAG}-Linux.deb" "ubuntu-24.04-${TAG}-Linux.deb" "ubuntu-24.04-${TAG}-arm64-cbmc-Linux.deb"; do
    url="https://github.com/diffblue/cbmc/releases/download/${TAG}/${asset}"
    echo "trying $url"
    if curl -sL --fail -o /tmp/cbmc_dl.deb "$url"; then
        break
    fi
    asset=""
done
if [ -z "${asset:-}" ] || [ ! -s /tmp/cbmc_dl.deb ]; then
    echo "ERROR: не удалось скачать CBMC (сеть/прокси?). См. комментарий про release-assets в начале скрипта." >&2
    exit 1
fi

# deb = ar-архив с data.tar.xz внутри; распаковываем без sudo.
rm -rf /tmp/cbmc_extract && mkdir -p /tmp/cbmc_extract
if command -v dpkg-deb >/dev/null 2>&1; then
    dpkg-deb -x /tmp/cbmc_dl.deb /tmp/cbmc_extract
else
    (cd /tmp/cbmc_extract && ar x /tmp/cbmc_dl.deb && tar xf data.tar.xz)
fi

found=$(find /tmp/cbmc_extract -name cbmc -type f | head -1)
if [ -z "$found" ]; then
    echo "ERROR: бинарник cbmc не найден в пакете" >&2
    exit 1
fi
cp "$found" "$DEST/cbmc"
# goto-cc/goto-instrument могут понадобиться для будущих полных проверок
for tool in goto-cc goto-instrument goto-analyzer; do
    t=$(find /tmp/cbmc_extract -name "$tool" -type f | head -1)
    [ -n "$t" ] && cp "$t" "$DEST/$tool"
done
chmod +x "$DEST"/*

echo "installed:"
"$DEST/cbmc" --version | head -1
ls -la "$DEST"
