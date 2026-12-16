#!/usr/bin/env bash
# Publishes the tags anyone pushes to GitHub, for the launcher (make deploy-install sets
# it up; the systemd user timer ft_vox-deploy.timer runs it every minute):
#   v1.x.y           an official version. The tagged commit must be on main, have a
#                    non-empty [v1.x.y] in CHANGELOG.md, and build exactly version 1.x.y
#                    (scripts/publish-update.sh: next patch, or 1.<protocol>.0); its
#                    launcher is published too. Then the production server restarts on it
#                    (scripts/prod-server.sh deploy), if it is the latest version and the
#                    server runs another. A version already published is not published
#                    again (make publish pushes its own tag), but still reaches the server.
#   snapshot/<name>  the tagged commit as snapshot <name> (its [next] as notes), no
#                    launcher. Moving the tag replaces it, deleting the tag removes it.
# A tag is handled once per commit: to retry a failed one, move the tag to a new commit
# (or to any commit, for a published version whose server deploy failed).
# Pushed code never runs on this machine outside a container: each build runs in one
# with no network that only sees the exported source and the deps install copied, and
# the server runs in one (scripts/systemd/ft_vox-server.service). The scripts that
# publish and deploy are the copies install made of scripts/, not the tag's.
# What happens goes to <updates>/deploy.log, served with the updates, for collaborators.
#   deploy-tags.sh install <repo checkout>   (make deploy-install)
#   deploy-tags.sh                           poll once (the timer)
#   deploy-tags.sh server <snapshot name>    the production server on that snapshot's
#                                            pushed tag, whatever it runs (make prod-snapshot)
set -euo pipefail
DEPLOY_DIR=${DEPLOY_DIR:-$HOME/ft_vox-deploy}
UPDATES_DIR=${UPDATES_DIR:-$HOME/ft_vox-updates}
PROD_DIR=${PROD_DIR:-$HOME/ft_vox-server}
DEPLOY_REPO=${DEPLOY_REPO:-https://github.com/TheKrainBow/ft_vox.git}
IMAGE=ft_vox-build
repo=$DEPLOY_DIR/repo.git
bin=$DEPLOY_DIR/scripts # prod-server.sh takes $DEPLOY_DIR as its repo: ft_vox_server, scripts/systemd
seen=$DEPLOY_DIR/seen.txt # "<commit> <tag>" per handled tag
work=$DEPLOY_DIR/work

log() { echo "$(date -u '+%F %TZ') $*"; }
# "<commit> <tag>" for each tag, annotated ones peeled to their commit.
tags() { git -C "$repo" for-each-ref refs/tags --format='%(if)%(*objectname)%(then)%(*objectname)%(else)%(objectname)%(end) %(refname:strip=2)'; }

if [ "${1:-}" = install ]; then
	src=$2
	mkdir -p "$DEPLOY_DIR" "$UPDATES_DIR"
	rm -rf "$bin" "$DEPLOY_DIR/bin" && cp -r "$src/scripts" "$bin"
	docker build -q -t "$IMAGE" "$src/scripts/deploy"
	# The fetched deps (make windows-deps): the sandbox has no network to fetch them.
	rm -rf "$DEPLOY_DIR/deps" && mkdir -p "$DEPLOY_DIR/deps/includes"
	cp -r "$src/glm" "$src/third_party" "$DEPLOY_DIR/deps/"
	cp -r "$src/includes/GL" "$src/includes/stb_image.h" "$src/includes/stb_truetype.hpp" "$src/includes/miniaudio.h" "$src/includes/stb_vorbis.c" "$DEPLOY_DIR/deps/includes/"
	rm -f "$DEPLOY_DIR"/deps/third_party/*.zip "$DEPLOY_DIR"/deps/third_party/*.tgz
	[ -d "$repo" ] || git clone -q --bare "$DEPLOY_REPO" "$repo"
	git -C "$repo" fetch -q --prune --prune-tags origin '+refs/heads/main:refs/heads/main' '+refs/tags/*:refs/tags/*'
	# Tags already there are not published again.
	[ -f "$seen" ] || tags > "$seen"
	exit 0
fi

if [ "${1:-}" = server ]; then
	tag=snapshot/${2:-}
	git -C "$repo" fetch -q --prune --prune-tags origin '+refs/heads/main:refs/heads/main' '+refs/tags/*:refs/tags/*'
	commit=$(git -C "$repo" rev-parse --verify --quiet "refs/tags/$tag^{commit}") \
		|| { echo "No tag $tag on GitHub: make snapshot first." >&2; exit 1; }
	exec "$0" one "$commit" "$tag" server
fi

# deploy-tags.sh one <commit> <tag> [server]: handles one tag (its own process: set -e
# holds); with server, a snapshot tag only replaces the production server.
if [ "${1:-}" = one ]; then
	commit=$2 tag=$3
	# Its own build folder: the timer may be building a tag at the same time.
	[ "${4:-}" != server ] || work=$DEPLOY_DIR/work-server
	fail() { log "$tag: $*"; exit 1; }
	# Builds <commit> in the sandbox: make <targets> in $work.
	build() {
		rm -rf "$work" && mkdir -p "$work"
		git -C "$repo" archive "$commit" | tar -x -C "$work"
		cp -r "$DEPLOY_DIR/deps/." "$work/"
		log "$tag: building $(git -C "$repo" rev-parse --short "$commit")"
		timeout 30m docker run --rm --init --network none --user "$(id -u):$(id -g)" \
			--cap-drop ALL --security-opt no-new-privileges --memory 6g --pids-limit 1024 \
			-v "$work:/src" -w /src "$IMAGE" make -j"$(nproc)" "$@" > "$work.log" 2>&1 \
			|| { tail -n 40 "$work.log"; fail "build failed (last lines above)"; }
		protocol=$(sed -n 's/.*PROTOCOL_VERSION = \([0-9]*\);.*/\1/p' "$work/includes/Protocol.hpp")
		[[ $protocol =~ ^[0-9]+$ ]] || fail "no PROTOCOL_VERSION in includes/Protocol.hpp"
	}
	notes=$DEPLOY_DIR/notes.md
	git -C "$repo" show "$commit:CHANGELOG.md" > "$DEPLOY_DIR/CHANGELOG.md" 2>/dev/null || : > "$DEPLOY_DIR/CHANGELOG.md"
	if [[ $tag =~ ^v(1\.[0-9]+\.[0-9]+)$ ]]; then
		version=${BASH_REMATCH[1]}
		git -C "$repo" merge-base --is-ancestor "$commit" main || fail "the tagged commit is not on main"
		if [ -f "$UPDATES_DIR/versions/$version.txt" ]; then
			log "$tag: already published"
		else
			"$bin/changelog-section.sh" "$DEPLOY_DIR/CHANGELOG.md" "v$version" > "$notes"
			grep -q '[^[:space:]]' "$notes" || fail "no [v$version] notes in CHANGELOG.md (rename [next] to [v$version] under a fresh [next])"
			build ft_vox-windows.zip ft_vox-launcher.exe ft_vox_server
			want=$(DRY_RUN=1 "$bin/publish-update.sh" "$work/dist_win/ft_vox" "$UPDATES_DIR" "$protocol")
			[ -n "$want" ] || fail "no file changed since the last version: nothing to publish"
			[ "$want" = "$version" ] || fail "this build is version $want, not $version: tag v$want instead"
			NOTES=$notes "$bin/publish-update.sh" "$work/dist_win/ft_vox" "$UPDATES_DIR" "$protocol" "$work/ft_vox-launcher.exe"
			log "$tag: published for the launcher"
		fi
		# The server runs the latest version (the launcher reads server.txt): never an older one.
		[ "$(tail -n 1 "$UPDATES_DIR/versions.txt" | cut -d' ' -f1)" = "$version" ] || exit 0
		[ "$(cat "$PROD_DIR/version.txt" 2>/dev/null)" != "$version" ] || exit 0
		[ -f "$work/ft_vox_server" ] || build ft_vox_server
		# A moved tag of a published version: its server must still speak that version's protocol.
		[ "1.$protocol" = "${version%.*}" ] || fail "this commit has protocol $protocol, version $version is protocol $(cut -d. -f2 <<< "$version"): server not deployed"
		cp "$work/ft_vox_server" "$DEPLOY_DIR/ft_vox_server"
		PROD_DIR=$PROD_DIR UPDATES_DIR=$UPDATES_DIR "$bin/prod-server.sh" deploy || fail "the server was not restarted"
		log "$tag: server restarted on $version"
	elif [[ $tag == snapshot/* ]]; then
		name=${tag#snapshot/}
		[[ $name =~ ^[A-Za-z0-9._/-]{1,64}$ ]] || fail "snapshot name: letters, digits, . _ / - only (64 at most)"
		if [ "${4:-}" = server ]; then
			build ft_vox_server
			cp "$work/ft_vox_server" "$DEPLOY_DIR/ft_vox_server"
			# server.txt: the latest version of its protocol, else 1.<protocol>.0, so the
			# launcher marks what can join.
			served=$(awk -v p="1.$protocol." 'index($1, p) == 1 { v = $1 } END { print v }' "$UPDATES_DIR/versions.txt" 2>/dev/null || true)
			SNAPSHOT=$name SERVER_VERSION=${served:-1.$protocol.0} PROD_DIR=$PROD_DIR UPDATES_DIR=$UPDATES_DIR \
				"$bin/prod-server.sh" deploy || fail "the server was not restarted"
			rm -rf "$work"
			log "$tag: server restarted on this snapshot"
			exit 0
		fi
		"$bin/changelog-section.sh" "$DEPLOY_DIR/CHANGELOG.md" next > "$notes"
		[ -s "$notes" ] || echo "No notes in this snapshot's [next]." > "$notes"
		build ft_vox-windows.zip
		NOTES=$notes SNAPSHOT="$(date -u +%Y-%m-%d) $name $(git -C "$repo" rev-parse --short "$commit")" \
			"$bin/publish-update.sh" "$work/dist_win/ft_vox" "$UPDATES_DIR" "$protocol"
		log "$tag: published"
	fi
	exit 0
fi

out=$UPDATES_DIR/deploy.log
if [ -f "$out" ] && [ "$(stat -c %s "$out")" -gt 1000000 ]; then tail -n 2000 "$out" > "$out.tmp" && mv "$out.tmp" "$out"; fi
exec >> "$out" 2>&1
git -C "$repo" fetch -q --prune --prune-tags origin '+refs/heads/main:refs/heads/main' '+refs/tags/*:refs/tags/*' || { log "git fetch failed"; exit 1; }
now=$(tags)
# seen.txt without <tag>'s line, plus <line> if given.
mark() { { awk -v t="$1" '$2 != t' "$seen"; [ -z "${2:-}" ] || echo "$2"; } > "$seen.tmp"; mv "$seen.tmp" "$seen"; }
# Deleted snapshot tags: their snapshot goes.
while read -r commit tag; do
	[[ $tag == snapshot/* ]] || continue
	awk -v t="$tag" '$2 == t { f = 1 } END { exit !f }' <<< "$now" && continue
	log "$tag: tag deleted"
	"$bin/publish-update.sh" --delete-snapshot "$UPDATES_DIR" "${tag#snapshot/}" || true
	mark "$tag"
done < <(cat "$seen")
# New or moved tags.
while read -r commit tag; do
	[ -n "$tag" ] || continue
	grep -qxF "$commit $tag" "$seen" && continue
	if [[ $tag =~ ^v || $tag == snapshot/* ]]; then
		"$0" one "$commit" "$tag" < /dev/null || log "$tag: FAILED"
	fi
	mark "$tag" "$commit $tag"
done <<< "$now"
rm -rf "$work"
