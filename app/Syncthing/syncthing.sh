#!/bin/sh

. /opt/muos/script/var/config.sh

APP_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
ST_BIN="$APP_DIR/bin/syncthing"
ST_ENABLED="$APP_DIR/enabled"
ST_PORT="$(cat "$APP_DIR/port" 2>/dev/null)"
ST_PORT=${ST_PORT:-7070}
ST_URL="http://127.0.0.1:$ST_PORT"
ST_EVENTS="startup content_finish network_connect sleep shutdown"
ST_OPTIONS="$APP_DIR/options"
ST_DOWNLOAD="$APP_DIR/.download"
ST_RELEASES="https://api.github.com/repos/syncthing/syncthing/releases/latest"

ROM_MOUNT="$(GET_VAR "device" "storage/rom/mount")"
SD_MOUNT="$(GET_VAR "device" "storage/sdcard/mount")"

if [ -n "$SD_MOUNT" ] && [ -d "$SD_MOUNT/MUOS/syncthing" ]; then
	ST_HOME="$SD_MOUNT/MUOS/syncthing"
else
	ST_HOME="$ROM_MOUNT/MUOS/syncthing"
fi

ST_KEY_FILE="$ST_HOME/muos_api_key"
ST_LOG="$ROM_MOUNT/MUOS/log/syncthing.log"
ST_PID="/tmp/muos_syncthing.pid"

API_KEY() {
	if [ ! -s "$ST_KEY_FILE" ]; then
		mkdir -p "$ST_HOME"
		tr -dc 'A-Za-z0-9' </dev/urandom 2>/dev/null | head -c 32 >"$ST_KEY_FILE"
	fi
	cat "$ST_KEY_FILE"
}

API() {
	ST_METHOD=$1
	ST_PATH=$2
	curl --silent --fail --connect-timeout 1 --max-time 5 -X "$ST_METHOD" \
		-H "X-API-Key: $(API_KEY)" "$ST_URL$ST_PATH"
}

RUNNING() {
	[ -s "$ST_PID" ] || return 1
	ST_RUN_PID=$(cat "$ST_PID")
	[ "$(cat "/proc/$ST_RUN_PID/comm" 2>/dev/null)" = syncthing ]
}

INSTALLED() {
	[ -s "$ST_BIN" ]
}

VERSION() {
	INSTALLED || return 1
	[ -x "$ST_BIN" ] || chmod 755 "$ST_BIN" 2>/dev/null
	"$ST_BIN" version 2>/dev/null | sed -n 's/^syncthing \(v[^ ]*\).*/\1/p'
}

RELEASE_ARCH() {
	case "$(uname -m)" in
		aarch64 | arm64) printf 'arm64' ;;
		armv7* | armv6* | arm) printf 'arm' ;;
		x86_64) printf 'amd64' ;;
		i?86) printf '386' ;;
		*) return 1 ;;
	esac
}

UPDATE() {
	ST_ARCH=$(RELEASE_ARCH) || return 2
	ST_LATEST=$(curl --silent --fail --location --max-time 20 "$ST_RELEASES" |
		sed -n 's/.*"tag_name": *"\(v[^"]*\)".*/\1/p' | head -n 1)
	[ -n "$ST_LATEST" ] || return 2
	[ "$(VERSION)" = "$ST_LATEST" ] && return 3

	ST_ASSET="syncthing-linux-$ST_ARCH-$ST_LATEST.tar.gz"
	ST_BASE="https://github.com/syncthing/syncthing/releases/download/$ST_LATEST"

	rm -rf "$ST_DOWNLOAD"
	mkdir -p "$ST_DOWNLOAD" || return 2
	if ! curl --silent --fail --location --max-time 600 -o "$ST_DOWNLOAD/$ST_ASSET" "$ST_BASE/$ST_ASSET" ||
		! curl --silent --fail --location --max-time 30 -o "$ST_DOWNLOAD/sha256sum.txt.asc" "$ST_BASE/sha256sum.txt.asc"; then
		rm -rf "$ST_DOWNLOAD"
		return 2
	fi

	ST_EXPECTED=$(sed -n "s/^\([0-9a-f]\{64\}\)  $ST_ASSET\$/\1/p" "$ST_DOWNLOAD/sha256sum.txt.asc")
	ST_ACTUAL=$(sha256sum "$ST_DOWNLOAD/$ST_ASSET" | cut -d ' ' -f 1)
	if [ -z "$ST_EXPECTED" ] || [ "$ST_EXPECTED" != "$ST_ACTUAL" ]; then
		rm -rf "$ST_DOWNLOAD"
		return 4
	fi

	ST_NEW="$ST_DOWNLOAD/syncthing-linux-$ST_ARCH-$ST_LATEST/syncthing"
	gzip -dc "$ST_DOWNLOAD/$ST_ASSET" | tar -xf - -C "$ST_DOWNLOAD"
	chmod 755 "$ST_NEW" 2>/dev/null
	if ! [ -s "$ST_NEW" ] || ! "$ST_NEW" version >/dev/null 2>&1; then
		rm -rf "$ST_DOWNLOAD"
		return 4
	fi

	ST_WAS_RUNNING=0
	RUNNING && ST_WAS_RUNNING=1
	STOP
	mkdir -p "$(dirname "$ST_BIN")"
	mv -f "$ST_NEW" "$ST_BIN"
	rm -rf "$ST_DOWNLOAD"
	sync
	[ "$ST_WAS_RUNNING" -eq 1 ] && START
	return 0
}

START() {
	RUNNING && return 0
	INSTALLED || return 5
	[ -x "$ST_BIN" ] || chmod 755 "$ST_BIN" 2>/dev/null
	mkdir -p "$ST_HOME" "$(dirname "$ST_LOG")"
	ST_KEY=$(API_KEY)
	setsid "$ST_BIN" serve \
		--home="$ST_HOME" \
		--gui-address="0.0.0.0:$ST_PORT" \
		--gui-apikey="$ST_KEY" \
		--no-port-probing \
		--no-browser \
		--no-upgrade \
		</dev/null >"$ST_LOG" 2>&1 &
	echo "$!" >"$ST_PID"
}

SCAN() {
	RUNNING || return 0
	API POST /rest/db/scan >/dev/null
}

WAIT_IDLE() {
	RUNNING || return 0
	ST_LIMIT=${1:-8}
	ST_TRIES=0
	while [ "$ST_TRIES" -lt "$ST_LIMIT" ]; do
		ST_BUSY=0
		for ST_FOLDER in $(API GET /rest/config/folders | sed -n 's/.*"id": *"\([^"]*\)".*/\1/p'); do
			API GET "/rest/db/status?folder=$ST_FOLDER" | grep -q '"state": *"idle"' || ST_BUSY=1
		done
		[ "$ST_BUSY" -eq 0 ] && return 0
		sleep 1
		ST_TRIES=$((ST_TRIES + 1))
	done
	return 1
}

STOP() {
	RUNNING || return 0
	API POST /rest/system/shutdown >/dev/null
	ST_TRIES=0
	while RUNNING && [ "$ST_TRIES" -lt 10 ]; do
		sleep 0.5
		ST_TRIES=$((ST_TRIES + 1))
	done
	RUNNING && kill "$ST_RUN_PID"
	rm -f "$ST_PID"
	return 0
}

OPTION() {
	ST_OPTION_VALUE=$(sed -n "s/^$1=//p" "$ST_OPTIONS" 2>/dev/null | tail -n 1)
	[ "${ST_OPTION_VALUE:-1}" = 1 ]
}

ADDRESS() {
	ip -4 -o addr show "$(GET_VAR "device" "network/iface")" 2>/dev/null | sed -n 's/.* inet \([0-9.]*\).*/\1/p' | head -n 1
}

INFO() {
	printf 'enabled=%s\n' "$([ -f "$ST_ENABLED" ] && echo 1 || echo 0)"
	printf 'port=%s\n' "$ST_PORT"
	printf 'address=%s\n' "$(ADDRESS)"
	printf 'version=%s\n' "$(VERSION)"
	if RUNNING; then
		printf 'running=1\n'
		printf 'id=%s\n' "$(API GET /rest/system/status | sed -n 's/.*"myID": *"\([^"]*\)".*/\1/p' | head -n 1)"
		printf 'folders=%s\n' "$(API GET /rest/config/folders | grep -c '"id":')"
		printf 'devices=%s\n' "$(($(API GET /rest/config/devices | grep -c '"deviceID":') - 1))"
		if WAIT_IDLE 1; then printf 'state=idle\n'; else printf 'state=syncing\n'; fi
	else
		printf 'running=0\n'
	fi
}

HOOK_ROOT() {
	printf '%s/hook' "$MUOS_STORE_DIR"
}

INSTALL_HOOKS() {
	for ST_EVENT in $ST_EVENTS; do
		case "$ST_EVENT" in
			startup) ST_ACTION=start ;;
			content_finish | network_connect) ST_ACTION=scan ;;
			sleep) ST_ACTION=flush ;;
			shutdown) ST_ACTION=halt ;;
		esac
		if [ "$ST_EVENT" != startup ] && ! OPTION "$ST_EVENT"; then
			[ "$ST_EVENT" = shutdown ] && ST_ACTION=stop || {
				rm -f "$(HOOK_ROOT)/$ST_EVENT/syncthing.sh"
				continue
			}
		fi
		mkdir -p "$(HOOK_ROOT)/$ST_EVENT"
		printf '#!/bin/sh\n\n[ -f "%s" ] && exec sh "%s" %s\n' \
			"$APP_DIR/syncthing.sh" "$APP_DIR/syncthing.sh" "$ST_ACTION" >"$(HOOK_ROOT)/$ST_EVENT/syncthing.sh"
	done
}

REMOVE_HOOKS() {
	for ST_EVENT in $ST_EVENTS; do
		rm -f "$(HOOK_ROOT)/$ST_EVENT/syncthing.sh"
	done
}

ENABLE() {
	INSTALLED || return 5
	: >"$ST_ENABLED"
	INSTALL_HOOKS
	SET_VAR "config" "settings/advanced/user_init" 1
	START
}

DISABLE() {
	rm -f "$ST_ENABLED"
	REMOVE_HOOKS
	STOP
}

case "$1" in
	start) [ ! -f "$ST_ENABLED" ] || START ;;
	scan) SCAN ;;
	flush)
		SCAN
		WAIT_IDLE 8
		;;
	halt)
		SCAN
		WAIT_IDLE 6
		STOP
		;;
	stop) STOP ;;
	enable) ENABLE ;;
	disable) DISABLE ;;
	status) RUNNING ;;
	info) INFO ;;
	restart)
		STOP
		[ ! -f "$ST_ENABLED" ] || START
		;;
	hooks) [ ! -f "$ST_ENABLED" ] || INSTALL_HOOKS ;;
	update) UPDATE ;;
	version) VERSION ;;
	*)
		printf 'Usage: %s {start|scan|flush|halt|stop|enable|disable|status|info|restart|hooks|update|version}\n' "$0" >&2
		exit 1
		;;
esac
