#!/bin/bash
# Build the web preview: the simulator as WebAssembly, in a page that is the
# player. docs/web-preview.md has the why and the how.
#
#   tools/webpreview/build.sh [build dir]        default: build-web
#
# The page comes out in <build dir>/dist. Needs what the simulator needs
# (gcc, perl, zip, ffmpeg) less SDL; Emscripten is fetched into
# ~/.cache/rockbox-emsdk unless $EMSDK names one.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
mkdir -p "${1:-$ROOT/build-web}"
BUILD=$(cd "${1:-$ROOT/build-web}" && pwd)
DIST=$BUILD/dist
EMVER=4.0.23
JOBS=$(nproc)

# Plugins of one file all go in. Of the larger ones, these: the rest are
# games and emulators the size of the firmware.
PLUGINS='clock fft fractals imageviewer pacbox pictureflow reversi shortcuts sudoku tagcache text_viewer'
# The library in card.sh is AAC; the other two for whoever adds a file.
CODECS='aac mpa flac'

export EMSDK=${EMSDK:-$HOME/.cache/rockbox-emsdk}
if [ ! -x "$EMSDK/upstream/bin/clang" ]; then
  mkdir -p "$EMSDK"
  curl -sSfL "https://github.com/emscripten-core/emsdk/archive/refs/tags/$EMVER.tar.gz" |
    tar xz --strip-components=1 -C "$EMSDK"
  "$EMSDK/emsdk" install $EMVER
  "$EMSDK/emsdk" activate $EMVER
fi
EMCC=$EMSDK/upstream/emscripten/emcc
LLVM=$EMSDK/upstream/bin
EM_CFLAGS=$("$EMCC" --cflags 2>/dev/null)
export EM_CFLAGS WEB_MARKS=$BUILD/marks

cd "$BUILD"
if [ ! -f Makefile ]; then
  PATH=$HERE:$PATH "$ROOT/tools/configure" --target=hibyr1 --type=S --sdl-threads
fi
mkdir -p marks
"$HERE/cc" -DSTART -c "$HERE/module-marks.c" -o marks/start.o
"$HERE/cc" -c "$HERE/module-marks.c" -o marks/end.o

# Not a debug build, for the player is not: DEBUG goes.
make -j"$JOBS" CC="$HERE/cc" AR="$LLVM/llvm-ar" RANLIB="$LLVM/llvm-ranlib" DEBUG= \
  SELECTED_PLUGINS_SUBDIRS="$(printf "$ROOT/apps/plugins/%s " $PLUGINS)" \
  CODECS="$(printf "$BUILD/lib/rbcodec/codecs/%s.codec " $CODECS)" \
  bin codecs rocks

# Every codec and plugin the build made, as a table for modules.c.
find apps/plugins lib/rbcodec/codecs -name '*.module.o' | LC_ALL=C sort > modules.list
sed 's|.*/||; s|\.module\.o$||' modules.list |
  awk '{ id = $0; gsub(/[^A-Za-z0-9_]/, "_", id); printf "MODULE(\"%s\", %s)\n", $0, id }' > modules.h

INC=$(sed -n 's/^export TARGET_INC=//p' Makefile | sed "s|\$(FIRMDIR)|$ROOT/firmware|g")
for src in sdl-web modules; do
  "$HERE/cc" -std=gnu99 -DHAVE_CONFIG_H -DHIBY_R1 -DSIMULATOR -DTARGET_ID=124 \
    -DMEMORYSIZE=16 $INC -I"$HERE/shim" -I. -I"$ROOT/firmware/export" \
    -I"$ROOT/firmware/include" -I"$ROOT/firmware/kernel/include" \
    -c "$HERE/$src.c" -o "$src.o"
done

# Nothing below 64K: a pointer there is a language id (VIRT_PTR, settings.h).
"$EMCC" ${WEB_LDFLAGS:--O2} -o rockbox.js sdl-web.o modules.o $(cat modules.list) \
  -Wl,--start-group $(cat rockboxui.objects) -Wl,--end-group -lm \
  -Wl,--wrap=lcd_update_rect \
  -sASYNCIFY -sASYNCIFY_STACK_SIZE=16384 -sSTACK_SIZE=262144 \
  -sGLOBAL_BASE=131072 -sINITIAL_MEMORY=100663296 -sMODULARIZE -sEXPORT_NAME=createRockbox \
  -sENVIRONMENT=web,node -sFORCE_FILESYSTEM -sINVOKE_RUN=0 \
  -sEXPORTED_FUNCTIONS=_main,_malloc,_free \
  -sEXPORTED_RUNTIME_METHODS=FS,ENV,HEAPU8,HEAP16,stringToNewUTF8

# What an install puts on a card. simdisk is that and the test library, for
# simctl.sh; card is what the page ships: the release's themes as well, one
# of them on, and something behind every menu.
make DEBUG= PREFIX="$BUILD/simdisk" install
# These two time the hardware, in loops that would never let the page back in.
rm -f simdisk/.rockbox/rocks/*/test_gfx.rock simdisk/.rockbox/rocks/*/test_disk.rock
[ -d card/Music ] || bash "$HERE/card.sh" card
if [ ! -d simdisk/Music ]; then
  cp -r card/Music simdisk/
  find simdisk/Music -name '*.lrc' -delete
fi
RB=card/.rockbox
rm -rf "$RB"
cp -r simdisk/.rockbox "$RB"
for d in wps fonts icons; do cp -r "$ROOT/themes/$d/." "$RB/$d/"; done
cp "$ROOT"/themes/*.cfg "$RB/themes/"
grep -v '^#' "$ROOT/themes/Snappy V2.cfg" > "$RB/config.cfg"

rm -rf "$DIST"
mkdir -p "$DIST"
VERSION=$(sed -n 's/^#define RBVERSION "\(.*\)"/\1/p' rbversion.h)
python3 "$HERE/pack.py" "$DIST/player.txt" rockbox.wasm card
cp rockbox.js "$DIST/"
sed "s|@VERSION@|$VERSION|g; s|@BYTES@|$(wc -c < "$DIST/player.txt")|" \
  "$HERE/index.html" > "$DIST/index.html"
ls -l "$DIST"
