#!/usr/bin/env bash
# YMVita build script -- no make, no cmake required.
#
#   ./build.sh            full build -> build/YMVita.vpk
#   ./build.sh clean      wipe build artefacts
#
# Requires VITASDK (default D:/VITASDK). Verified with GCC 15.2.0 + the vita-* host tools.
#
# WHY -Os AND NOT -O2:
#   vita-elf-create (host binary in this SDK snapshot) crashes hard
#   (exit 0xC0000006, no message, no .velf written) when its input ELF was
#   built with -O1 or -O2. The same sources built with -Os or -O0 pass cleanly.
#   Bisected by linking subsets of the app; every subset passes at -Os.
#   Do NOT "optimise" this flag without re-running the whole pipeline -- the
#   failure is silent and looks like an empty build.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$ROOT"

VITASDK="${VITASDK:-D:/VITASDK}"
BIN="$VITASDK/bin"
CC="$BIN/arm-vita-eabi-gcc.exe"
SYSROOT="$VITASDK/arm-vita-eabi"

OUT="build"
OBJ="$OUT/obj"
ELF="$OUT/YMVita.elf"
VELF="$OUT/YMVita.velf"
EBOOT="$OUT/eboot.bin"
SFO="$OUT/param.sfo"
VPK="$OUT/YMVita.vpk"

TITLE="YMVita"
TITLE_ID="YMVIT0001"
APP_VER="00.01"

if [ "${1:-}" = "clean" ]; then
    rm -rf "$OUT"
    echo "clean: removed $OUT/"
    exit 0
fi

# ---- preflight -------------------------------------------------------------
for f in "$CC" "$BIN/vita-elf-create.exe" "$BIN/vita-make-fself.exe" \
         "$BIN/vita-mksfoex.exe" "$BIN/vita-pack-vpk.exe"; do
    if [ ! -x "$f" ]; then
        echo "FATAL: missing $f  (set VITASDK, e.g. export VITASDK=D:/VITASDK)" >&2
        exit 1
    fi
done

CFLAGS="-O0 -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -I$SYSROOT/include -I$SYSROOT/include/freetype2"
# App libs (curl/mpg123/vorbis/vita2d/freetype + their transitive deps) FIRST,
# then the Sce* stub libraries. Order of app libs matters for static linking:
# curl needs mbedtls/mbedcrypto/mbedx509; vorbisfile needs vorbis+ogg; all need z.
APP_LIBS="-lvita2d -lcurl -lmbedtls -lmbedcrypto -lmbedx509 \
 -lmpg123 -lvorbisfile -lvorbis -logg -lfreetype -lbz2 -lpng16 -lz -lzstd -lpthread -lm"
APP_LIBS="$(echo "$APP_LIBS" | tr '\n' ' ')"
STUB_LIBS="-lSceDisplay_stub -lSceGxm_stub -lSceCtrl_stub -lSceTouch_stub -lSceSysmodule_stub \
 -lSceNet_stub -lSceNetCtl_stub -lSceAudio_stub -lSceKernelThreadMgr_stub \
 -lSceSysmem_stub -lSceProcessmgr_stub -lSceIofilemgr_stub -lSceFios2_stub \
 -lSceCommonDialog_stub -lSceAppUtil_stub -lSceAppMgr_stub -lScePgf_stub_weak -lScePvf_stub -lScePower_stub -lSceLibKernel_stub"
STUB_LIBS="$(echo "$STUB_LIBS" | tr '\n' ' ')"
LIBS="$APP_LIBS $STUB_LIBS"

mkdir -p "$OBJ"

# ---- 1. bitmap fonts (host-side bake, ASCII + Cyrillic) --------------------
echo "== [1/7] fonts"
if [ ! -f src/font_data.h ]; then
    python tools/genfont.py
else
    echo "   src/font_data.h present ($(wc -c < src/font_data.h) bytes)"
    echo "   rerun 'python tools/genfont.py' to rebake 16/24/32 px"
fi

# ---- 2. LiveArea assets ---------------------------------------------------
echo "== [2/7] sce_sys assets"
if [ ! -f sce_sys/icon0.png ]; then
    python tools/make_assets.py
else
    echo "   sce_sys/icon0.png + livearea present"
fi

# ---- 3. compile -----------------------------------------------------------
echo "== [3/7] compile (-Os)"
SRCS="src/main.c src/render.c src/config.c src/net.c src/ym_api.c src/ui.c src/json.c src/audio.c src/search.c src/ime.c src/cover.c src/downloads.c src/library.c src/lyrics.c"
for s in $SRCS; do
    o="$OBJ/$(basename "${s%.c}").o"
    echo "   CC $s"
    # shellcheck disable=SC2086
    $CC $CFLAGS -c "$s" -o "$o"
done

# ---- 4. link --------------------------------------------------------------
echo "== [4/7] link -> $ELF"
# -Wl,-q keeps relocation info: vita-elf-create refuses a binary without it.
# shellcheck disable=SC2086
$CC -Wl,-q $OBJ/*.o -o "$ELF" $LIBS

# ---- 5. elf -> velf -------------------------------------------------------
echo "== [5/7] vita-elf-create"
if ! "$BIN/vita-elf-create.exe" -s "$ELF" "$VELF"; then
    echo "FATAL: vita-elf-create failed (see the -Os note at the top of this script)" >&2
    exit 1
fi
[ -s "$VELF" ] || { echo "FATAL: $VELF was not produced" >&2; exit 1; }

# ---- 6. eboot.bin (compressed segments) ----------------------------------
echo "== [6/7] vita-make-fself"
# -c = zlib-compressed segments, required by the 3.6x loader
"$BIN/vita-make-fself.exe" -c "$VELF" "$EBOOT"

# ---- 7. sfo + vpk ---------------------------------------------------------
echo "== [7/7] param.sfo + vpk"
"$BIN/vita-mksfoex.exe" -s TITLE_ID="$TITLE_ID" -s APP_VER="$APP_VER" \
    -s CATEGORY=gd "$TITLE" "$SFO"

"$BIN/vita-pack-vpk.exe" -s "$SFO" -b "$EBOOT" \
    -a "assets/font_atlas.bin=assets/font_atlas.bin" \
    -a "sce_sys/icon0.png=sce_sys/icon0.png" \
    -a "sce_sys/livearea/contents/bg.png=sce_sys/livearea/contents/bg.png" \
    -a "sce_sys/livearea/contents/startup.png=sce_sys/livearea/contents/startup.png" \
    -a "sce_sys/livearea/contents/template.xml=sce_sys/livearea/contents/template.xml" \
    "$VPK"

echo
echo "== OK -- install $VPK with VitaShell"
ls -la "$ELF" "$VELF" "$EBOOT" "$SFO" "$VPK"
