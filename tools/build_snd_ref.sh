#!/bin/sh
# Build the sound reference (tools/snd_ref/snd_ref.cpp) into build/snd_ref/snd_ref.
# It runs the game's own 68000 sound driver on Mednafen's 68000 and SCSP cores
# (GPL-2), which are fetched here and never enter the repository.
set -e
VERSION=${MEDNAFEN_VERSION:-1.32.1}
SHA256=de7eb94ab66212ae7758376524368a8ab208234b33796625ca630547dbc83832
ROOT=$(cd "$(dirname "$0")/.." && pwd)
WORK="$ROOT/build/snd_ref"
TARBALL="mednafen-$VERSION.tar.xz"
mkdir -p "$WORK/dl" "$WORK/src"
cd "$WORK"
[ -f "dl/$TARBALL" ] || curl -fL -o "dl/$TARBALL" "https://mednafen.github.io/releases/files/$TARBALL"
if [ "$VERSION" = 1.32.1 ]; then
    echo "$SHA256  dl/$TARBALL" | shasum -a 256 -c - >/dev/null
fi
[ -f src/mednafen/src/ss/scsp.inc ] || tar xf "dl/$TARBALL" -C src \
    mednafen/COPYING mednafen/src/hw_cpu/m68k mednafen/src/ss/scsp.h mednafen/src/ss/scsp.inc
M="$WORK/src/mednafen/src"
# <mednafen/...> resolves to the stand-in header first, then to Mednafen's tree.
mkdir -p "$WORK/include"
ln -sfn "$M" "$WORK/include/mednafen"
CXXFLAGS="-std=c++17 -w -I $ROOT/tools/snd_ref -I $WORK/include -I $M/ss"
# Forced inlining makes the 68000 core take many minutes to compile; it doesn't need it.
${CXX:-c++} $CXXFLAGS -O1 -DSND_REF_PLAIN_INLINE -c "$M/hw_cpu/m68k/m68k.cpp" -o m68k.o
${CXX:-c++} $CXXFLAGS -O2 "$ROOT/tools/snd_ref/snd_ref.cpp" m68k.o -o snd_ref
echo "built $WORK/snd_ref"
