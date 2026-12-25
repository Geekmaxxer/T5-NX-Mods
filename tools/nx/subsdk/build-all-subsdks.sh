#!/usr/bin/env bash
# Rebuild (or --restamp) all 3 Atmosphere subsdk engine mods (AnimatedCamos SP/MP subsdk0
# and ZMSaver SP subsdk1) against the current built SP & MP main NSOs, stage them into
# build-nx/out/{AnimatedCamos,ZMSaver}-Atmosphere/, and verify exact Build ID + symbol parity.
set -euo pipefail
export DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}
export DEVKITA64="$DEVKITPRO/devkitA64"
export PATH="$DEVKITA64/bin:$DEVKITPRO/tools/bin:/ucrt64/bin:/usr/bin:$PATH"

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$SCRIPT_DIR/../../.." && pwd)"

RESTAMP=0
for arg in "$@"; do
  case "$arg" in
    --restamp) RESTAMP=1 ;;
    -h|--help)
      echo "Usage: build-all-subsdks.sh [--restamp]"
      exit 0
      ;;
    *) echo "Unknown option: $arg" >&2; exit 2 ;;
  esac
done

SP_NSO="$REPO/build-nx/NX-build/OpenBLOPS-NX.nso"
MP_NSO="$REPO/build-nx/NX-build/OpenBLOPS-NX-MP.nso"
SP_ELF="$REPO/build-nx/NX-build/sp/KisakBlack.elf"
MP_ELF="$REPO/build-nx/NX-build/mp/KisakBlack.elf"

for f in "$SP_NSO" "$MP_NSO" "$SP_ELF" "$MP_ELF"; do
  [[ -f "$f" ]] || { echo "ERROR: Missing $f (build SP & MP Switch NSOs first)" >&2; exit 1; }
done

# 1. Animated Camos SP & MP (subsdk0, 1 tiny TU -> always fast to compile fresh)
bash "$SCRIPT_DIR/build-subsdk.sh" \
  --mode sp --name "AnimatedCamos" \
  --main-nso "$SP_NSO" --main-elf "$SP_ELF" \
  --out-dir "$REPO/build-nx/out/subsdk/sp" --out-name subsdk0 \
  -I"$REPO/AnimatedCamos-NSO/src" \
  -- "$REPO/AnimatedCamos-NSO/src/animated_camos_subsdk.cpp"

bash "$SCRIPT_DIR/build-subsdk.sh" \
  --mode mp --name "AnimatedCamos" \
  --main-nso "$MP_NSO" --main-elf "$MP_ELF" \
  --out-dir "$REPO/build-nx/out/subsdk/mp" --out-name subsdk0 \
  -I"$REPO/AnimatedCamos-NSO/src" \
  -- "$REPO/AnimatedCamos-NSO/src/animated_camos_subsdk.cpp"

# 2. ZMSaver SP (subsdk1): fast --restamp reuses cached .o files when present
OBJ_DIR="$REPO/build-nx/out/subsdk/sp/obj-subsdk1-sp"
if [[ "$RESTAMP" -eq 1 && -f "$OBJ_DIR/src_4_g_zmsaver_sp.o" ]]; then
  SP_BID_BYTES="$(python3 -c 'import sys,pathlib; d=pathlib.Path(sys.argv[1]).read_bytes(); assert d[:4]==b"NSO0"; print(",".join(f"0x{x:02x}" for x in d[0x40:0x54]))' "$SP_NSO")"
  echo "[subsdk] Fast-restamping ZMSaver (subsdk1, sp) from cached objects..."
  aarch64-none-elf-gcc -march=armv8-a -fPIC -x assembler-with-cpp \
    -DT5_NX_TARGET_MODE=1 \
    -DT5_NX_MOD_NAME="\"ZMSaver\"" \
    -DT5_NX_TARGET_BUILD_ID_BYTES="$SP_BID_BYTES" \
    -c "$SCRIPT_DIR/subsdk_crt0.S" -o "$OBJ_DIR/subsdk_crt0.o"
  aarch64-none-elf-g++ -nostdlib -shared -fPIC \
    -Wl,-T,"$SCRIPT_DIR/subsdk.ld" \
    -Wl,-Bsymbolic -Wl,--gc-sections -Wl,-z,text -Wl,-z,norelro \
    -Wl,--hash-style=both -Wl,--allow-shlib-undefined -Wl,--build-id=sha1 \
    "$OBJ_DIR/subsdk_crt0.o" \
    "$OBJ_DIR/src_0_zmsaver_subsdk.o" \
    "$OBJ_DIR/src_1_zmsaver_thumbnail.o" \
    "$OBJ_DIR/src_2_zmsaver_ui.o" \
    "$OBJ_DIR/src_3_zmsaver_capture.o" \
    "$OBJ_DIR/src_4_g_zmsaver_sp.o" \
    -lgcc -o "$REPO/build-nx/out/subsdk/sp/subsdk1_sp.elf"
  elf2nso "$REPO/build-nx/out/subsdk/sp/subsdk1_sp.elf" "$REPO/build-nx/out/subsdk/sp/subsdk1"
else
  bash "$SCRIPT_DIR/build-subsdk.sh" \
    --mode sp --name "ZMSaver" \
    --main-nso "$SP_NSO" --main-elf "$SP_ELF" \
    --out-dir "$REPO/build-nx/out/subsdk/sp" --out-name subsdk1 \
    -I"$REPO/ZMSaver-NSO/src" -I"$REPO/src/game_mp" -fexceptions -fpermissive -Wno-narrowing -w \
    -- \
    "$REPO/ZMSaver-NSO/src/zmsaver_subsdk.cpp" \
    "$REPO/ZMSaver-NSO/src/zmsaver_thumbnail.cpp" \
    "$REPO/ZMSaver-NSO/src/zmsaver_ui.cpp" \
    "$REPO/ZMSaver-NSO/src/game_mp/zmsaver_capture.cpp" \
    "$REPO/ZMSaver-NSO/src/game_mp/g_zmsaver_sp.cpp"
fi

# 3. Stage into Atmosphere bundles & verify final staged binaries
mkdir -p \
  "$REPO/build-nx/out/AnimatedCamos-Atmosphere/atmosphere/contents/0100B01015000000/exefs" \
  "$REPO/build-nx/out/AnimatedCamos-Atmosphere/atmosphere/contents/0100B01015002000/exefs" \
  "$REPO/build-nx/out/ZMSaver-Atmosphere/atmosphere/contents/0100B01015000000/exefs"

cp -f "$REPO/build-nx/out/subsdk/sp/subsdk0" "$REPO/build-nx/out/AnimatedCamos-Atmosphere/atmosphere/contents/0100B01015000000/exefs/subsdk0"
cp -f "$REPO/build-nx/out/subsdk/mp/subsdk0" "$REPO/build-nx/out/AnimatedCamos-Atmosphere/atmosphere/contents/0100B01015002000/exefs/subsdk0"
for variant in With-Misty-Normal With-Misty-Goth Without-Misty; do
  if [[ -d "$REPO/build-nx/out/AnimatedCamos-Atmosphere/$variant/atmosphere/contents/0100B01015000000/exefs" ]]; then
    cp -f "$REPO/build-nx/out/subsdk/sp/subsdk0" "$REPO/build-nx/out/AnimatedCamos-Atmosphere/$variant/atmosphere/contents/0100B01015000000/exefs/subsdk0"
  fi
  if [[ -d "$REPO/build-nx/out/AnimatedCamos-Atmosphere/$variant/atmosphere/contents/0100B01015002000/exefs" ]]; then
    cp -f "$REPO/build-nx/out/subsdk/mp/subsdk0" "$REPO/build-nx/out/AnimatedCamos-Atmosphere/$variant/atmosphere/contents/0100B01015002000/exefs/subsdk0"
  fi
done
cp -f "$REPO/build-nx/out/subsdk/sp/subsdk1" "$REPO/build-nx/out/ZMSaver-Atmosphere/atmosphere/contents/0100B01015000000/exefs/subsdk1"

python3 "$SCRIPT_DIR/verify-subsdk.py" --main-elf "$SP_ELF" --main-nso "$SP_NSO" \
  --subsdk-elf "$REPO/build-nx/out/subsdk/sp/subsdk0_sp.elf" \
  --subsdk-nso "$REPO/build-nx/out/AnimatedCamos-Atmosphere/atmosphere/contents/0100B01015000000/exefs/subsdk0" --mode sp
python3 "$SCRIPT_DIR/verify-subsdk.py" --main-elf "$MP_ELF" --main-nso "$MP_NSO" \
  --subsdk-elf "$REPO/build-nx/out/subsdk/mp/subsdk0_mp.elf" \
  --subsdk-nso "$REPO/build-nx/out/AnimatedCamos-Atmosphere/atmosphere/contents/0100B01015002000/exefs/subsdk0" --mode mp
python3 "$SCRIPT_DIR/verify-subsdk.py" --main-elf "$SP_ELF" --main-nso "$SP_NSO" \
  --subsdk-elf "$REPO/build-nx/out/subsdk/sp/subsdk1_sp.elf" \
  --subsdk-nso "$REPO/build-nx/out/ZMSaver-Atmosphere/atmosphere/contents/0100B01015000000/exefs/subsdk1" --mode sp
if [[ -f "$REPO/tools/nx/sync-ready-bundle.py" ]]; then
  python3 "$REPO/tools/nx/sync-ready-bundle.py" --repo "$REPO" || true
fi
echo "=== All 3 Atmosphere subsdks built, staged, and verified ==="
