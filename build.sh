#!/bin/sh

set -eu

ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
XTOOL=${XTOOL:-$HOME/x-tools/aarch64-buildroot-linux-gnu}
CROSS_COMPILE=${CROSS_COMPILE:-$XTOOL/bin/aarch64-buildroot-linux-gnu-}
CC=${CC:-${CROSS_COMPILE}gcc}
STRIP=${STRIP:-${CROSS_COMPILE}strip}
SYSROOT=${SYSROOT:-$("$CC" -print-sysroot)}
VERSION=${VERSION:-$(cat "$ROOT/VERSION")}

BUILD="$ROOT/build"
STAGE="$BUILD/stage"
DIST="$ROOT/dist"
ARCHIVE="$DIST/Syncthing-$VERSION.muxapp"

rm -rf "$BUILD"
mkdir -p "$STAGE" "$DIST"

cp -R "$ROOT/app/Syncthing" "$STAGE/"

"$CC" -O2 -Wall -Wextra -D_REENTRANT -I"$SYSROOT/usr/include/SDL2" \
	-o "$STAGE/Syncthing/syncthing-ui" "$ROOT/src/syncthing-ui.c" -lSDL2 -lSDL2_ttf
"$STRIP" "$STAGE/Syncthing/syncthing-ui"

chmod 755 "$STAGE/Syncthing/syncthing-ui" "$STAGE/Syncthing/mux_launch.sh" "$STAGE/Syncthing/syncthing.sh"

rm -f "$ARCHIVE"
(cd "$STAGE" && zip -qr9 -X "$ARCHIVE" Syncthing)

printf 'Built %s\n' "$ARCHIVE"
