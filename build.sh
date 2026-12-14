#!/bin/sh
# Builds vodka-bink-fix.dll with the mingw-w64 cross compiler.
# The build is deterministic: the same source and compiler give the same
# file, so the SHA-256 of a release can be checked by building it yourself.
set -eu
CC=${CC:-x86_64-w64-mingw32-gcc}
mkdir -p build
$CC -shared -O2 -s \
    -nostdlib -fno-builtin -fno-stack-protector -mno-stack-arg-probe \
    -Wall -Wextra -Wno-unused-parameter \
    -Wl,--entry=DllMainCRTStartup \
    -Wl,--no-insert-timestamp -Wl,--exclude-all-symbols \
    -Wl,--dynamicbase -Wl,--nxcompat -Wl,--high-entropy-va \
    -o build/vodka-bink-fix.dll src/vodka-bink-fix.c -lkernel32
sha256sum build/vodka-bink-fix.dll
