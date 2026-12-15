#!/bin/sh
# Packs the release files into dist/ (run ./build.sh first):
#   vodka-bink-fix.dll
#   vodka-bink-fix-v<version>.zip   (the DLL and the license)
#   SHA256SUMS.txt
#   notes.md                        (release notes from CHANGELOG.md)
# The zip has fixed timestamps and permissions and is not compressed, so it is
# the same every time, on any system.
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root"
version=$(sed -n 's/^#define FIX_VERSION "\(.*\)"$/\1/p' src/vodka-bink-fix.c)
[ -n "$version" ] || { echo "FIX_VERSION not found in src/vodka-bink-fix.c" >&2; exit 1; }
zip="vodka-bink-fix-v$version.zip"

rm -rf dist
mkdir -p dist
cp build/vodka-bink-fix.dll dist/
python3 - "$zip" <<'EOF'
import sys, zipfile
def add(z, name, path):
    info = zipfile.ZipInfo(name, date_time=(2026, 1, 1, 0, 0, 0))
    info.external_attr = 0o644 << 16
    info.compress_type = zipfile.ZIP_STORED  # no compression: the same bytes with any zlib
    with open(path, "rb") as f:
        z.writestr(info, f.read())
with zipfile.ZipFile("dist/" + sys.argv[1], "w") as z:
    add(z, "vodka-bink-fix.dll", "build/vodka-bink-fix.dll")
    add(z, "LICENSE.txt", "LICENSE")
EOF
(cd dist && sha256sum vodka-bink-fix.dll "$zip" > SHA256SUMS.txt)

# Release notes: this version's CHANGELOG section, then install steps and hashes.
{
    awk -v v="$version" '/^## /{p = ($2 == v); next} p' CHANGELOG.md | sed '/./,$!d'
    echo "## Install"
    echo
    echo "Copy \`vodka-bink-fix.dll\` (from the zip) into vodka's mods folder: in the vodka launcher, open **Mods** and then the **Mods folder** (the \`mods\` folder next to \`vodka.exe\`). Details are in the [README](https://github.com/${GITHUB_REPOSITORY:-jannes-31/vodka-bink-fix}#install)."
    echo
    echo "## SHA-256"
    echo
    echo '```'
    cat dist/SHA256SUMS.txt
    echo '```'
} > dist/notes.md

cat dist/SHA256SUMS.txt
