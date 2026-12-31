#!/bin/sh
# Configure OpenRCT2 for m68k-amigaos.
#   usage: configure.sh <build-dir> <deps-prefix> [amiga-gcc-prefix]   (default ~/opt/amiga16)
# Then:  make -C <build-dir> openrct2 openrct2-cli
# AMIGA_LTO=1 optimises the 68060 program as a whole when it is linked. In the emulated 68060, with 2,770 guests,
# the game's logic takes 12 % less time and drawing 8 % less. The code is made at the link, so the link must name
# the 68060, and by -march: the same choice as -m68060 would bring in the FPU libraries with some compilers.
# OPENRCT2_SMALL_MEMORY: the limits RCT2 itself had (255 rides, maps of 256 x 256), so that parks fit in 128 MB.
set -e
BD="${1:?build dir required}"; DEPS="${2:?deps prefix required (see build-deps.sh)}"; AMIGA="${3:-$HOME/opt/amiga16}"
if [ -n "$AMIGA_LTO" ]; then
  AMIGA_CPU_FLAGS="-m68060 -msoft-float -flto"
  AMIGA_RUNTIME_CPU_FLAGS="-march=68060 -mtune=68060 -msoft-float -flto=${AMIGA_LTO_JOBS:-2} -w"
fi
shift "$(( $# >= 3 ? 3 : 2 ))"
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
export PKG_CONFIG_LIBDIR="$DEPS/lib/pkgconfig" PKG_CONFIG_PATH=""
cmake -S "$ROOT" -B "$BD" \
  -DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/toolchains/m68k-amigaos.cmake" -DAMIGA_PREFIX="$AMIGA" -DAMIGA_DEPS="$DEPS" \
  -DAMIGA_RUNTIME_CPU_FLAGS="${AMIGA_RUNTIME_CPU_FLAGS:--m68000 -msoft-float}" \
  -DCMAKE_EXE_LINKER_FLAGS="${AMIGA_RUNTIME_CPU_FLAGS:--m68000 -msoft-float} -mcrt=nix20" \
  -DAMIGA_CPU_FLAGS="${AMIGA_CPU_FLAGS:--m68020 -msoft-float}" -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$DEPS" \
  -DOPENRCT2_SMALL_MEMORY=ON -DDISABLE_NETWORK=ON -DDISABLE_HTTP=ON -DDISABLE_TTF=ON -DDISABLE_OPENGL=ON -DDISABLE_FLAC=ON -DDISABLE_VORBIS=ON \
  -DDISABLE_VERSION_CHECKER=ON -DDISABLE_DISCORD_RPC=ON -DDISABLE_GOOGLE_BENCHMARK=ON -DENABLE_SCRIPTING=OFF \
  -DWITH_TESTS=OFF -DDISABLE_IPO=ON -DDOWNLOAD_TITLE_SEQUENCES=OFF -DDOWNLOAD_OBJECTS=OFF -DDOWNLOAD_OPENSFX=OFF \
  -DDOWNLOAD_OPENMUSIC=OFF -DOPENRCT2_USE_CCACHE=OFF "$@"
