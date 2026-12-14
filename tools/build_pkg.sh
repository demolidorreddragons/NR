#!/usr/bin/env bash
set -euo pipefail
export DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# App-generation gate (Deniz: nothing stuck in a gate passes
# without being fixed before generating an app): refuse to
# build if the shader visible path regresses to structural
# descriptor/hook_submit blockers or loses its display
# wiring. Exact remaining blocker stays named in the gate.
python3 "$ROOT/tools/check_shader_visible_gate.py" "$ROOT"
# App-generation gate (Deniz, 2026-12-13): nothing stuck behind
# a gate passes without fixing it before generating the app.
# Own DLSZIKA MLP is the visible path; ceded graph is
# optional/unproven and not a dependency. Refuse if own
# executor/shader/FG/menu wiring regresses.
python3 "$ROOT/tools/check_own_neural_gate.py" "$ROOT"
# FG gate: no generated frame presented on console yet.
python3 "$ROOT/tools/check_fg_app_gate.py" "$ROOT"
: "${OO_PS4_TOOLCHAIN:?OO_PS4_TOOLCHAIN is required}"
: "${GOLDHEN_SDK:?GOLDHEN_SDK is required}"
STAGE="$ROOT/build/pkg-stage"
OUT="$ROOT/dist/pkg"
TOOLS="$OO_PS4_TOOLCHAIN/bin/linux"
PKGTOOL="${PKGTOOL_CORE:-$TOOLS/PkgTool.Core}"
TITLE_ID="PNEU00001"
APP_VERSION="${APP_VERSION:-01.18}"
if [[ ! "$APP_VERSION" =~ ^[0-9]{2}\.[0-9]{2}$ ]]; then
  echo "APP_VERSION must use Sony XX.YY format (for example 01.01)." >&2
  exit 1
fi
# Fail closed on downgrade/same-version full-base overwrite: the
# audited installed PNEU00001 app is APP_VER 01.10, PKG 016
# already claimed 01.11 with different bytes (see
# docs/PKG_INSTALLER.md). A menu PKG must be strictly newer
# than both, so a rebuilt PKG never reuses a claimed version.
APP_VERSION_NUM=$((10#${APP_VERSION%.*} * 100 + 10#${APP_VERSION#*.}))
if [[ "$APP_VERSION_NUM" -le 117 ]]; then
  echo "APP_VERSION $APP_VERSION is not newer than PKG 022 01.17; refusing to build a downgrade/same-version full-base PKG." >&2
  exit 1
fi
echo "APP_VERSION: $APP_VERSION (PKG 022 claimed 01.17)"
CONTENT_ID="IV0000-PNEU00001_00-PS4NEURALENG0000"
# Release number is embedded in the user-facing PKG filename and preserved by the PS4 bridge.
# The bridge clears its persistent workspace before downloading this build's artifact.
PKG_NUMBER="$(tr -d '[:space:]' < "$ROOT/PKG_BUILD_NUMBER")"
if [[ ! "$PKG_NUMBER" =~ ^[0-9]{3,}$ ]]; then
  echo "PKG_BUILD_NUMBER must contain at least three digits." >&2
  exit 1
fi
# Single source for the user-facing identity: PKG 023 is
# DLSZIKA experimental 0.23, file DLSZIKA-experimental-0.23.pkg.
# QA and staging derive the same name from PKG_BUILD_NUMBER.
PKG_NUMBER_INT=$((10#$PKG_NUMBER))
EXPERIMENTAL_VERSION="$(printf '%d.%02d' $((PKG_NUMBER_INT / 100)) $((PKG_NUMBER_INT % 100)))"
PKG_FILENAME="DLSZIKA-experimental-${EXPERIMENTAL_VERSION}.pkg"
# APP_VER must move with PKG_BUILD_NUMBER (016/01.11 ...
# 023/01.18, docs/PKG_INSTALLER.md): bumping only the PKG
# number would rebuild the claimed APP_VER with new bytes
# and the console refuses the same-version overwrite.
# A claimed APP_VER is skipped by bumping both numbers.
EXPECTED_APP_NUM=$((95 + PKG_NUMBER_INT))
if [[ "$APP_VERSION_NUM" -ne "$EXPECTED_APP_NUM" ]]; then
  printf 'APP_VERSION %s does not match PKG %s; expected %02d.%02d. Bump PKG_BUILD_NUMBER and APP_VERSION together.\n' \
    "$APP_VERSION" "$PKG_NUMBER" \
    $((EXPECTED_APP_NUM / 100)) $((EXPECTED_APP_NUM % 100)) >&2
  exit 1
fi
# The menu log line hardcodes the same identity; refuse to
# ship a PKG whose on-screen/log version disagrees with
# the filename/SFO (stale 0.22 log inside a 0.23 PKG).
if ! grep -Fq "menu entered DLSZIKA experimental $EXPERIMENTAL_VERSION" \
      "$ROOT/installer/menu_app.cpp" ||
   ! grep -Fq "(PKG $PKG_NUMBER, APP_VER $APP_VERSION)" \
      "$ROOT/installer/menu_app.cpp"; then
  echo "installer/menu_app.cpp menu log identity does not match PKG $PKG_NUMBER / experimental $EXPERIMENTAL_VERSION / APP_VER $APP_VERSION." >&2
  exit 1
fi

rm -rf "$STAGE"
mkdir -p "$STAGE/sce_sys/about" "$STAGE/sce_module" "$OUT"
test -s "$ROOT/dist/ps4/ps4_neural_engine.prx"
cp "$ROOT/dist/ps4/ps4_neural_engine.prx" "$STAGE/ps4_neural_engine.prx"
cp "$ROOT/assets/icon0.png" "$STAGE/sce_sys/icon0.png"

# OpenOrbis homebrew packages need these runtime support modules in app0.
# Without them, the PKG can install but the PS4 may report that the app is
# corrupted when it is launched.
SAMPLE="$OO_PS4_TOOLCHAIN/samples/piglet"
for required in "$SAMPLE/sce_module/libc.prx" \
                "$SAMPLE/sce_module/libSceFios2.prx" \
                "$SAMPLE/sce_sys/about/right.sprx"; do
  test -s "$required" || {
    echo "PKG_STAGE: required OpenOrbis runtime support file missing: $required" >&2
    exit 1
  }
done
cp "$SAMPLE/sce_module/libc.prx" "$STAGE/sce_module/libc.prx"
cp "$SAMPLE/sce_module/libSceFios2.prx" "$STAGE/sce_module/libSceFios2.prx"
cp "$SAMPLE/sce_sys/about/right.sprx" "$STAGE/sce_sys/about/right.sprx"

clang --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables \
  -isysroot "$OO_PS4_TOOLCHAIN" -isystem "$OO_PS4_TOOLCHAIN/include" \
  -isystem /usr/include/x86_64-linux-gnu -I"$GOLDHEN_SDK/include" \
  -c "$ROOT/installer/main.c" -o "$STAGE/installer.o"

# Config menu screen + host menu/raster contracts (same objects
# the PRX links; no <cmath>/<algorithm> in these TUs).
MENU_OBJS=""
for src in installer/menu_app.cpp \
           platform/ps4/gcn8/host/render_config_menu.cpp \
           platform/ps4/gcn8/host/fps_bubble_raster.cpp \
           platform/ps4/gcn8/host/frame_generator.cpp \
           platform/ps4/gcn8/host/neural_toggle.cpp \
           platform/ps4/gcn8/host/framebuffer_adapter.cpp \
           platform/ps4/gcn8/host/adaptive_sr_scheduler.cpp; do
  obj="$STAGE/$(basename "$src" .cpp).o"
  clang++ --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables \
    -fno-exceptions -fno-rtti -std=c++17 \
    -isysroot "$OO_PS4_TOOLCHAIN" -isystem "$OO_PS4_TOOLCHAIN/include" \
    -isystem "$OO_PS4_TOOLCHAIN/include/c++/v1" \
    -isystem /usr/include/x86_64-linux-gnu -I"$GOLDHEN_SDK/include" \
    -c "$ROOT/$src" -o "$obj"
  MENU_OBJS="$MENU_OBJS $obj"
done

# Match the OpenOrbis sample linker flags: let link.x/crt1.o define startup.
ld.lld -m elf_x86_64 -pie --script "$OO_PS4_TOOLCHAIN/link.x" \
  --eh-frame-hdr -L"$OO_PS4_TOOLCHAIN/lib" "$STAGE/installer.o" $MENU_OBJS \
  -lc -lkernel -lSceSystemService -lc++ \
  "$OO_PS4_TOOLCHAIN/lib/crt1.o" \
  -o "$STAGE/installer.elf"
test -s "$STAGE/installer.elf"
# PKG 018 crashed before main (CE-34878-0, klog 0xa0020101
# PRX_NOT_RESOLVED_FUNCTION): its eboot direct-imported
# Pad/UserService/direct-memory/equeue symbols the launching
# pre-menu eboot did not. Those resolve at runtime now; this
# gate fails the build if a non-allowlisted direct import or
# DT_NEEDED module ever re-enters the eboot.
python3 "$ROOT/tools/check_eboot_imports.py" "$STAGE/installer.elf"
readelf -h "$STAGE/installer.elf" | grep -Eq 'Class:[[:space:]]+ELF64'
readelf -h "$STAGE/installer.elf" | grep -Eq 'Machine:[[:space:]]+Advanced Micro Devices X86-64'
readelf -h "$STAGE/installer.elf" | grep -Eq 'Entry point address:[[:space:]]+0x[1-9a-fA-F]'

# create-fself embeds DT_SCE_FILENAME; use a package-relative input filename.
(
  cd "$STAGE"
  AUTHINFO="000000000000000000000000001C004000FF000000000080000000000000000000000000000000000000008000400040000000000000008000000000000000080040FFFF000000F000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
  "$TOOLS/create-fself" -in=installer.elf -out=installer.oelf \
    --eboot "eboot.bin" --paid 0x3800000000000035 --authinfo "$AUTHINFO"
)
test -s "$STAGE/eboot.bin"

"$PKGTOOL" sfo_new "$STAGE/sce_sys/param.sfo"
sfo() {
  "$PKGTOOL" sfo_setentry "$STAGE/sce_sys/param.sfo" "$1" \
    --type "$2" --maxsize "$3" --value "$4"
}
sfo APP_TYPE Integer 4 1
sfo APP_VER Utf8 8 "$APP_VERSION"
sfo ATTRIBUTE Integer 18 0
sfo CATEGORY Utf8 4 gde
sfo FORMAT Utf8 4 obs
sfo CONTENT_ID Utf8 48 "$CONTENT_ID"
sfo DOWNLOAD_DATA_SIZE Integer 4 0
sfo SYSTEM_VER Integer 4 1020
# User-facing name derived above (PKG 023 -> 0.23);
# APP_VER/VERSION above stay the internal 01.18.
sfo TITLE Utf8 128 "DLSZIKA experimental $EXPERIMENTAL_VERSION"
sfo TITLE_ID Utf8 12 "$TITLE_ID"
sfo VERSION Utf8 8 "$APP_VERSION"

# Fake PKG Tools resolves an associated base package's storage type from
# PARAM.SFO PUBTOOLINFO. Keep it explicit in the base PKG (GP4 storage_type
# alone is not sufficient for its patch app:unknown lookup).
sfo PUBTOOLINFO Utf8 512 "c_date=$(date -u +%Y%m%d),img0_l0_size=7,img0_l1_size=0,img0_sc_ksize=512,img0_pc_ksize=832,st_type=digital50"

# Validate all staged files before building. param.sfo and icon0.png are
# PKG metadata entries; pkg_extract exposes the uroot payload, not those entries.
for required in "$STAGE/ps4_neural_engine.prx" "$STAGE/eboot.bin" \
                "$STAGE/sce_sys/param.sfo" "$STAGE/sce_sys/icon0.png" \
                "$STAGE/sce_sys/about/right.sprx" \
                "$STAGE/sce_module/libc.prx" "$STAGE/sce_module/libSceFios2.prx"; do
  test -s "$required" || { echo "PKG_STAGE: missing or empty: $required" >&2; exit 1; }
done

rm -f "$OUT"/*.pkg
cd "$STAGE"
"$TOOLS/create-gp4" -out package.gp4 --content-id="$CONTENT_ID" \
  --files "eboot.bin ps4_neural_engine.prx sce_sys/param.sfo sce_sys/icon0.png sce_sys/about/right.sprx sce_module/libc.prx sce_module/libSceFios2.prx"
"$PKGTOOL" pkg_build package.gp4 "$OUT"
pkg="$(find "$OUT" -maxdepth 1 -type f -name '*.pkg' -print -quit)"
test -n "$pkg" && test -s "$pkg"
numbered_pkg="$OUT/$PKG_FILENAME"
mv "$pkg" "$numbered_pkg"
pkg="$numbered_pkg"
echo "PKG_NUMBER: $PKG_NUMBER (DLSZIKA experimental $EXPERIMENTAL_VERSION, APP_VER $APP_VERSION)"
echo "PKG_FILE: $PKG_FILENAME"
echo "VALIDATION_STAGE: checking PKG hashes and signatures"
"$PKGTOOL" pkg_validate --verbose "$pkg"
echo "VALIDATION_STAGE: PKG hash/signature check passed"
VERIFY="$STAGE/pkg-verify"
rm -rf "$VERIFY" && mkdir -p "$VERIFY"
echo "EXTRACTION_STAGE: extracting PKG payload for file-level verification"
"$PKGTOOL" pkg_extract --verbose "$pkg" "$VERIFY"
echo "EXTRACTION_STAGE: PKG payload extraction completed"
echo "VERIFY_STAGE: checking extracted uroot payload"
find "$VERIFY" -maxdepth 5 -type f -printf '%p (%s bytes)\\n' | sort
python3 - "$VERIFY" "$ROOT/dist/ps4/ps4_neural_engine.prx" \
  "$STAGE/eboot.bin" <<'PY'
import hashlib
import os
import sys

root = sys.argv[1]
required = {"ps4_neural_engine.prx", "eboot.bin", "keystone", "libc.prx", "libSceFios2.prx", "right.sprx"}
found = {}
for current, _, files in os.walk(root):
    for name in files:
        path = os.path.join(current, name)
        size = os.path.getsize(path)
        if name in required and size > 0:
            if name in found:
                print(f"VERIFY_STAGE: duplicate extracted {name}", file=sys.stderr)
                raise SystemExit(1)
            found[name] = path
            print(f"VERIFY_STAGE: found {name} ({size} bytes)")
missing = sorted(required - set(found))
if missing:
    print("VERIFY_STAGE: missing or empty extracted payload: " + ", ".join(missing), file=sys.stderr)
    raise SystemExit(1)
# Presence is not identity: the packaged PRX/eboot must be
# byte-identical to the ones this build staged, or a stale
# or swapped payload ships under the new version name.
def sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()

for name, staged in (("ps4_neural_engine.prx", sys.argv[2]),
                     ("eboot.bin", sys.argv[3])):
    if sha256(found[name]) != sha256(staged):
        print(f"VERIFY_STAGE: extracted {name} differs from staged {staged}", file=sys.stderr)
        raise SystemExit(1)
    print(f"VERIFY_STAGE: extracted {name} hash matches staged file")
print("VERIFY_STAGE: extracted executable payload is complete")
PY
sha256sum "$pkg"
echo "PKG generated and validated: $pkg"
