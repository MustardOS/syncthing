#!/bin/sh
# HELP: Syncthing keeps your saves and other folders in step with your own Syncthing devices. Open it to download Syncthing, turn it on or off and change its settings.
# ICON: syncthing
# GRID: Syncthing

. /opt/muos/script/var/retro.sh

APP_DIR="${1:-$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)}"
APP_BIN="syncthing-ui"

SETUP_APP "$APP_BIN" ""

cd "$APP_DIR" || exit 1
[ -x "./$APP_BIN" ] || chmod 755 "./$APP_BIN"

"./$APP_BIN" "$APP_DIR"
