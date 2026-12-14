#!/bin/sh
# Builds the mod and its tests with mingw-w64 and runs the tests under Wine.
#
#   tests/run.sh [path/to/larp-image-cb71456919aada87.dll]
#
# Given the path to your own copy of vodka's cached Bink image (in
# %APPDATA%\app.skuza.vodka\cache\images), it also runs the game's real
# Bink bit reader against the mod. That file is part of the game, so it is
# not included here.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(dirname "$here")
CC=${CC:-x86_64-w64-mingw32-gcc}
WINE=${WINE:-}
if [ -z "$WINE" ]; then
    for w in wine64 /usr/lib/wine/wine64 wine; do
        if command -v "$w" >/dev/null 2>&1; then WINE=$w; break; fi
    done
fi
[ -n "$WINE" ] || { echo "Wine not found; install it or set WINE=/path/to/wine64" >&2; exit 1; }
bink=""
if [ $# -ge 1 ]; then bink=$(cd "$(dirname "$1")" && pwd)/$(basename "$1"); fi

cd "$root"
./build.sh
work="$root/build/test"
rm -rf "$work"
mkdir -p "$work"
cp build/vodka-bink-fix.dll "$work/"
$CC -shared -O2 -nostdlib -Wl,--entry=DllMainCRTStartup -o "$work/larp-image-test.dll" tests/fake_bink.c -lkernel32
$CC -O2 -o "$work/test_main.exe" tests/test_main.c
$CC -O2 -o "$work/keep_test.exe" tests/keep_test.c
$CC -O2 -o "$work/real_bink_test.exe" tests/real_bink_test.c

export WINEDEBUG=-all
export WINEDLLOVERRIDES="mscoree,mshtml="
export WINEPREFIX="${WINEPREFIX:-$root/build/wineprefix}"
: "${USER:=$(id -un)}"
export USER
if [ -z "${XDG_RUNTIME_DIR:-}" ] || [ ! -d "$XDG_RUNTIME_DIR" ]; then
    XDG_RUNTIME_DIR=$(mktemp -d)
    export XDG_RUNTIME_DIR
fi

cd "$work"
status=0
echo "== synthetic tests (fake Bink)"
"$WINE" test_main.exe || status=1
echo "== LARP_ARENA_KEEP"
env -u LARP_ARENA_KEEP "$WINE" keep_test.exe || status=1
LARP_ARENA_KEEP=1000 "$WINE" keep_test.exe || status=1
echo "== real Bink bit reader"
if [ -n "$bink" ]; then
    cp "$bink" larp-image-cb71456919aada87.dll
    "$WINE" real_bink_test.exe || status=1
else
    echo "SKIP  pass the path to your vodka's cached larp-image-cb71456919aada87.dll to run it"
fi
echo
echo "== vodka-bink-fix.log"
cat vodka-bink-fix.log
echo
if [ $status -eq 0 ]; then echo "All tests passed."; else echo "Some tests FAILED."; fi
exit $status
