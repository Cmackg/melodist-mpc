#!/usr/bin/env bash
# Build Melodist: skin, both MPC binaries, and the MPC OS 3.10.1 plugin folder (zip) for every MPC.
#
#   ./build.sh [version]          (default: the VERSION file)
#
# Needs (no Docker):
#   MV   a checkout of github.com/3dthc/mpc-vst-plugins at TOOLCHAIN_REF (default: ../mpc-vst-plugins)
#   python3 with Pillow and Playwright (Chromium) for the skin, and ziglang (pip install ziglang) or zig on PATH
#   SDK  optional: a checkout of Akai's mpc-plugin-builder-sdk, to run its validator on the result
#
# Output: dist/Melodist-<version>-mpc.zip holding one folder, "Cmackg - VST - Melodist" (plugin.json with file32 +
# file64, both .so files, Plugin Skins/, version.xml, INSTALL.md). Copy that folder itself into "VST2 Plugins".
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
VERSION="${1:-$(cat "$HERE/VERSION")}"
MV="${MV:-$HERE/../mpc-vst-plugins}"
TOOLCHAIN_REF=860807012d78a1b997863fae618f72d0da5945d1
PY="${PYTHON:-python3}"
[ -f "$MV/wrapper/vst2_wrap.c" ] || { echo "MV=$MV is not an mpc-vst-plugins checkout" >&2; exit 1; }
[ "$(git -C "$MV" rev-parse HEAD 2>/dev/null)" = "$TOOLCHAIN_REF" ] || echo "note: $MV is not at $TOOLCHAIN_REF (the tested toolchain commit)" >&2
grep -q "#define MEL_VERSION \"$VERSION\"" src/melodist.c 2>/dev/null || grep -q "#define MEL_VERSION \"$VERSION\"" "$HERE/src/melodist.c" ||
  { echo "src/melodist.c MEL_VERSION is not $VERSION (SETUP shows it)" >&2; exit 1; }
if command -v zig >/dev/null; then ZIG=(zig); else ZIG=("$PY" -m ziglang); fi
SO=melodist.so
SKIN="vst/build/skin/Cmackg - VST - Melodist"
cd "$HERE"

echo "== skin and params.h"
"$PY" "$MV/tools/gen_vst.py" vst/vst.json | grep -v "overlap\|QLINK" || true

echo "== wrapper, patched (patches/: settings the host sets are never reported back as automation)"
cp "$MV/wrapper/vst2_wrap.c" vst/build/vst2_wrap.c
for p in patches/*.patch; do patch -s --no-backup-if-mismatch vst/build/vst2_wrap.c "$p"; echo "applied $p"; done
cp "$MV/wrapper/engine.h" vst/build/

echo "== binaries (zig: glibc 2.31 floor)"
for T in arm32 arm64; do
  case $T in
    arm32) TGT=(-target arm-linux-gnueabihf.2.31 -mcpu=cortex_a17); OUT=vst/build ;;
    arm64) TGT=(-target aarch64-linux-gnu.2.31 -mcpu=cortex_a55); OUT=vst/build/aarch64 ;;
  esac
  mkdir -p "$OUT"
  "${ZIG[@]}" cc "${TGT[@]}" -O2 -fPIC -shared -fvisibility=hidden -std=gnu11 -Wall -Wno-unused-parameter \
      -Isrc -Ivst/build -I"$MV/wrapper" src/melodist.c src/theory.c src/seq_out.c src/synth.c vst/build/vst2_wrap.c \
      -lm -ldl -lpthread -Wl,--no-undefined -s -o "$OUT/$SO"
  echo "$T: $(readelf -h "$OUT/$SO" | awk -F: '/Machine/{gsub(/^ +/,"",$2);print $2}'), highest glibc" \
       "$(readelf -V "$OUT/$SO" | grep -o 'GLIBC_[0-9.]*' | sort -uV | tail -1)"
done

echo "== package"
# CATALOG_TOOLS: an up-to-date open-mpc/mpc-vst-plugins checkout for packaging and the catalog check (default: MV)
CT="${CATALOG_TOOLS:-$MV}"
REL="$(mktemp -d)"
trap 'rm -rf "$REL"' EXIT
ABOUT="Melodies from the chords you pick on the pads: generate, vary and switch phrases live, in time with the sequencer."
# the scripted-UI version the skins need on MPC OS 3.10.1, as Akai's SDK writes it (0.1.0.0, never higher): in the skin's
# version.xml, so every zip below carries it
"$PY" - "$SKIN/version.xml" <<'PYEOF'
import sys
p = sys.argv[1]
s = open(p).read()
if "<uiversion>" not in s:
    s = s.replace("</version>", "</version>\n\t<uiversion>0.1.0.0</uiversion>", 1)
open(p, "w").write(s)
PYEOF
mkdir -p dist
rm -f dist/Melodist-"$VERSION"-mpc-*.zip
# the catalog's zips (open-mpc.github.io, the Plugin Manager, the installers): one per device generation, with the manifest
for a in "vst/build/$SO" "vst/build/aarch64/$SO"; do
  "$PY" "$CT/tools/release.py" --so "$a" --skin "$SKIN" --entry vst/build/pluginlist-entry.xml --version "$VERSION" \
        --id melodist --repo Cmackg/melodist-mpc --license MIT --about "$ABOUT" -o dist | tail -1
done
for z in dist/Melodist-"$VERSION"-mpc-armv7.zip dist/Melodist-"$VERSION"-mpc-aarch64.zip; do
  "$PY" "$CT/tools/catalog_check.py" "$z" --catalog | tail -1
done
"$PY" "$CT/tools/sdk_zip.py" "$REL/sdk.zip" dist/Melodist-"$VERSION"-mpc-armv7.zip dist/Melodist-"$VERSION"-mpc-aarch64.zip
mkdir -p "$REL/x" && (cd "$REL/x" && unzip -q ../sdk.zip)
DIR="$(ls -d "$REL"/x/*/)"
"$PY" - "$DIR/version.xml" <<'PYEOF'
import sys
p = sys.argv[1]
s = open(p).read()
if "<uiversion>" not in s:   # the scripted-UI version the skins need, as Akai's SDK writes it
    s = s.replace("</version>", "</version>\n\t<uiversion>0.1.0.0</uiversion>", 1)
open(p, "w").write(s)
PYEOF
mkdir -p dist
ZIP="$HERE/dist/Melodist-$VERSION-mpc.zip"
rm -f "$ZIP"
cp INSTALL.md "$DIR/INSTALL.md"
(cd "$REL/x" && zip -qr -X "$ZIP" "$(basename "$DIR")")   # one top-level folder: no wrapper folder when unzipped
echo "$ZIP"

if [ -n "${SDK:-}" ] && [ -f "$SDK/tools/validate.py" ]; then
  echo "== Akai SDK validator"
  "$PY" "$SDK/tools/validate.py" "$DIR" | tail -2
fi
