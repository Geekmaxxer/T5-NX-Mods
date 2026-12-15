#!/usr/bin/env bash
# Generic builder for OpenBLOPS-NX Atmosphere subsdk0..9 engine mods.
# Usage:
#   build-subsdk.sh --mode sp|mp --name <modName> --main-nso <main.nso> --main-elf <main.elf> \
#                   --out-dir <dir> --out-name <subsdk0|subsdk1> [extra -I/-D flags...] -- <src1.cpp> ...
set -euo pipefail
export DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}
export DEVKITA64="$DEVKITPRO/devkitA64"
export PATH="$DEVKITA64/bin:$DEVKITPRO/tools/bin:/ucrt64/bin:/usr/bin:$PATH"

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../../.." && pwd)"

MODE=""
MOD_NAME=""
MAIN_NSO=""
MAIN_ELF=""
OUT_DIR=""
OUT_NAME=""
EXTRA_FLAGS=()
SRCS=()

while [[ $# -gt 0 ]]; do
  case "$1" in
    --mode) MODE="$2"; shift 2 ;;
    --name) MOD_NAME="$2"; shift 2 ;;
    --main-nso) MAIN_NSO="$2"; shift 2 ;;
    --main-elf) MAIN_ELF="$2"; shift 2 ;;
    --out-dir) OUT_DIR="$2"; shift 2 ;;
    --out-name) OUT_NAME="$2"; shift 2 ;;
    --) shift; SRCS=("$@"); break ;;
    *) EXTRA_FLAGS+=("$1"); shift ;;
  esac
done

if [[ -z "$MODE" || -z "$MOD_NAME" || -z "$MAIN_NSO" || -z "$MAIN_ELF" || -z "$OUT_DIR" || -z "$OUT_NAME" || ${#SRCS[@]} -eq 0 ]]; then
  echo "Usage: build-subsdk.sh --mode sp|mp --name <mod> --main-nso <nso> --main-elf <elf> --out-dir <dir> --out-name <subsdkN> [flags...] -- <srcs...>" >&2
  exit 2
fi

mkdir -p "$OUT_DIR/obj-$OUT_NAME-$MODE"
OBJ_DIR="$OUT_DIR/obj-$OUT_NAME-$MODE"

TARGET_MODE_VAL=2
GAME_MODE_DEF="-DKISAK_MP"
if [[ "$MODE" == "sp" ]]; then
  TARGET_MODE_VAL=1
  GAME_MODE_DEF="-DKISAK_SP"
fi

BUILD_ID_BYTES="$(python3 -c "import sys,pathlib; d=pathlib.Path(sys.argv[1]).read_bytes(); assert d[:4]==b'NSO0'; b=d[0x40:0x54]; assert any(b); print(','.join(f'0x{x:02x}' for x in b))" "$MAIN_NSO")"
BUILD_ID_HEX="$(python3 -c "import sys,pathlib; print(pathlib.Path(sys.argv[1]).read_bytes()[0x40:0x54].hex())" "$MAIN_NSO")"
echo "[subsdk] Building '$MOD_NAME' ($OUT_NAME, $MODE) targeting Build ID $BUILD_ID_HEX"

ARCH_FLAGS=(
  -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIC -fno-plt
  -O2 -ffunction-sections -fdata-sections
  -D__SWITCH__ -DKISAK_NX -DKISAK_64BIT -DNX_DXVK -DOPENBLOPS_OFFLINE_MENUS
  -D_CRT_SECURE_NO_WARNINGS -DNDEBUG "$GAME_MODE_DEF"
  -fsigned-char -fno-strict-aliasing -fno-math-errno -fno-trapping-math
  -fwrapv -fms-extensions
  -fno-exceptions -fno-rtti
  -isystem "$DEVKITPRO/libnx/include"
  -isystem "$DEVKITPRO/portlibs/switch/include"
  -I"$REPO_ROOT/src/nx/compat"
  -I"$REPO_ROOT/src/compat/sse"
  -I"$REPO_ROOT/src/compat"
  -I"$REPO_ROOT"
  -I"$REPO_ROOT/src"
  -I"$REPO_ROOT/src/libs"
  -I"$REPO_ROOT/tl"
  -I"$REPO_ROOT/DemonWare"
  -include "$REPO_ROOT/src/nx/compat/nx_prefix.h"
)

# Assemble crt0 with exact target Build ID
aarch64-none-elf-gcc -march=armv8-a -fPIC -x assembler-with-cpp \
  -DT5_NX_TARGET_MODE="$TARGET_MODE_VAL" \
  -DT5_NX_MOD_NAME="\"$MOD_NAME\"" \
  -DT5_NX_TARGET_BUILD_ID_BYTES="$BUILD_ID_BYTES" \
  -c "$SCRIPT_DIR/subsdk_crt0.S" -o "$OBJ_DIR/subsdk_crt0.o"

OBJS=("$OBJ_DIR/subsdk_crt0.o")
idx=0
for src in "${SRCS[@]}"; do
  obj="$OBJ_DIR/src_${idx}_$(basename "${src%.*}").o"
  idx=$((idx + 1))
  echo "  CXX $(basename "$src")"
  aarch64-none-elf-g++ -std=gnu++20 "${ARCH_FLAGS[@]}" "${EXTRA_FLAGS[@]}" -c "$src" -o "$obj"
  OBJS+=("$obj")
done

ELF_OUT="$OUT_DIR/${OUT_NAME}_${MODE}.elf"
NSO_OUT="$OUT_DIR/${OUT_NAME}"

# Link without libc/libstdc++ so all heap, newlib devoptabs, and engine symbols
# resolve directly against main.nso's single runtime instance!
aarch64-none-elf-g++ -nostdlib -shared -fPIC \
  -Wl,-T,"$SCRIPT_DIR/subsdk.ld" \
  -Wl,-Bsymbolic \
  -Wl,--gc-sections \
  -Wl,-z,text \
  -Wl,-z,norelro \
  -Wl,--hash-style=both \
  -Wl,--allow-shlib-undefined \
  -Wl,--build-id=sha1 \
  "${OBJS[@]}" \
  -lgcc \
  -o "$ELF_OUT"

elf2nso "$ELF_OUT" "$NSO_OUT"
python3 "$SCRIPT_DIR/verify-subsdk.py" \
  --main-elf "$MAIN_ELF" \
  --main-nso "$MAIN_NSO" \
  --subsdk-elf "$ELF_OUT" \
  --subsdk-nso "$NSO_OUT" \
  --mode "$MODE"
