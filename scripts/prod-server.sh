#!/bin/bash
# The production dedicated server on this machine, as systemd user services that
# start at boot (needs linger: `loginctl enable-linger $USER`). Called by the
# Makefile's prod-* targets; build first (`make server`).
#   install   once: create PROD_DIR (taking the repo's server.cfg and worlds/ if it
#             has none), install the binary and both services, start them.
#   deploy    install the freshly built binary and restart the server (players are
#             warned in the chat, then disconnected).
#   cmd LINE  send a console command to the running server (see `make prod-log`).
#   console   attach: the server's output live, and each typed line sent as a
#             command (Ctrl+D or Ctrl+C detaches; the server keeps running).
set -euo pipefail

PROD_DIR=${PROD_DIR:-$HOME/ft_vox-server}
UPDATES_DIR=${UPDATES_DIR:-$HOME/ft_vox-updates}
UPDATES_PORT=${UPDATES_PORT:-8090}
UNIT_DIR=$HOME/.config/systemd/user
REPO=$(cd "$(dirname "$0")/.." && pwd)

die() { echo "prod-server: $*" >&2; exit 1; }

install_binary() {
	[ -x "$REPO/ft_vox_server" ] || die "no $REPO/ft_vox_server: run make server first"
	mkdir -p "$PROD_DIR"
	# Copy then rename: the running server keeps its file until it restarts.
	cp "$REPO/ft_vox_server" "$PROD_DIR/.ft_vox_server.new"
	mv -f "$PROD_DIR/.ft_vox_server.new" "$PROD_DIR/ft_vox_server"
	# The server runs the latest published version (make prod publishes first); the
	# launcher reads server.txt to mark the versions that can join. A snapshot
	# (make prod-snapshot) gives SERVER_VERSION, a version of its protocol, and SNAPSHOT:
	# its version.txt then names no version (the server shows 1.<p>.dev), so the next
	# published version's tag puts the server back on it.
	version=${SERVER_VERSION:-$(tail -n 1 "$UPDATES_DIR/versions.txt" 2>/dev/null | cut -d' ' -f1 || true)}
	if [ -n "$version" ]; then
		echo "${SNAPSHOT:+snapshot/}${SNAPSHOT:-$version}" > "$PROD_DIR/version.txt"
		echo "$version" > "$UPDATES_DIR/.server.txt.tmp"
		mv "$UPDATES_DIR/.server.txt.tmp" "$UPDATES_DIR/server.txt"
	fi
	# The players' debug logs, readable from the repo through logs/ (kept if it already exists).
	mkdir -p "$PROD_DIR/logs"
	[ -e "$REPO/logs" ] || [ -L "$REPO/logs" ] || ln -s "$PROD_DIR/logs" "$REPO/logs"
}

install_units() {
	# The server runs in this image (scripts/systemd/ft_vox-server.service).
	docker build -q -t ft_vox-build "$REPO/scripts/deploy" > /dev/null
	mkdir -p "$UNIT_DIR"
	for unit in ft_vox-server ft_vox-updates; do
		sed -e "s|@PROD_DIR@|$PROD_DIR|g" -e "s|@UPDATES_DIR@|$UPDATES_DIR|g" -e "s|@UPDATES_PORT@|$UPDATES_PORT|g" \
			"$REPO/scripts/systemd/$unit.service" > "$UNIT_DIR/$unit.service"
	done
	systemctl --user daemon-reload
}

send() {
	systemctl --user is-active --quiet ft_vox-server || die "ft_vox-server is not running"
	[ -p "$PROD_DIR/console" ] || die "no console FIFO in $PROD_DIR"
	# The server holds the FIFO open, so this does not block; the timeout covers a hang.
	timeout 5 sh -c 'printf "%s\n" "$1" > "$2"' sh "$1" "$PROD_DIR/console" || die "the server did not take the command"
}

case "${1:-}" in
install)
	mkdir -p "$PROD_DIR" "$UPDATES_DIR"
	if [ ! -e "$PROD_DIR/server.cfg" ] && [ -e "$REPO/server.cfg" ]; then
		# The op password is gone (ops are named with `op <name>`): drop its lines.
		grep -v -e '^opPassword=' -e '^# Players who enter it in game become op' "$REPO/server.cfg" > "$PROD_DIR/server.cfg"
		echo "Copied server.cfg from the repo"
	fi
	if [ ! -e "$PROD_DIR/worlds" ] && [ -d "$REPO/worlds" ]; then
		cp -a "$REPO/worlds" "$PROD_DIR/"
		echo "Copied worlds/ from the repo"
	fi
	install_binary
	install_units
	systemctl --user enable --now ft_vox-updates ft_vox-server
	systemctl --user --no-pager status ft_vox-server ft_vox-updates | grep -E '^●|Active:'
	;;
deploy)
	install_binary
	install_units
	if systemctl --user is-active --quiet ft_vox-server; then
		send "say Server restarting for an update" || true
		sleep 2
	fi
	systemctl --user restart ft_vox-server
	echo "ft_vox-server restarted with the new binary"
	;;
cmd)
	[ -n "${2:-}" ] || die 'usage: make prod-cmd CMD="op <name>"'
	send "$2"
	echo "Sent. Output: make prod-log"
	;;
console)
	systemctl --user is-active --quiet ft_vox-server || die "ft_vox-server is not running"
	journalctl --user -u ft_vox-server -n 20 -f -o cat &
	trap 'kill $! 2>/dev/null' EXIT
	sleep 0.3
	echo "-- attached: type commands (help for the list), Ctrl+D or Ctrl+C to detach --"
	while IFS= read -r -e line; do
		[ -n "$line" ] || continue
		history -s "$line"
		[ "$line" = stop ] && echo "(stop: the server shuts down until the next boot or make prod-server)"
		send "$line"
	done
	;;
*)
	die "usage: $0 install|deploy|cmd <line>|console"
	;;
esac
