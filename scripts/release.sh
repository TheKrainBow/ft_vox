#!/usr/bin/env bash
# make publish: builds the Windows game and publishes it as the next version, with
# its CHANGELOG.md notes and a git tag:
#   release.sh <updates folder>
# 1. From main with a clean tree only (the tag names what was built).
# 2. Builds, then asks publish-update.sh which version that build makes (DRY_RUN).
#    No file changed: only the launcher is published, no version, no tag.
# 3. [next] in CHANGELOG.md must not be empty: it becomes [v<version>] under a fresh
#    [next], committed as "Release v<version>" and tagged v<version>.
# 4. Publishes, with the notes as versions/<version>.md, then pushes commit and tag
#    together (--atomic).
# Any failure before that push undoes everything: the server's index comes back, the
# tag and the commit go, and [v<version>] is [next] again. Run it again once fixed.
set -euo pipefail
updates=$1
log=CHANGELOG.md
launcher=ft_vox-launcher.exe
dist=dist_win/ft_vox

[ "$(git rev-parse --abbrev-ref HEAD)" = main ] || { echo "Publish from main (make snapshot builds a branch)." >&2; exit 1; }
git diff --quiet HEAD || { echo "Uncommitted changes: commit them first, the tag must match the build." >&2; exit 1; }

# Without the updates folder (any machine but the server's): only commit, tag and push;
# the server's scripts/deploy-tags.sh builds and publishes the tag, and restarts the server.
if [ ! -d "$updates" ]; then
	url=${UPDATES_URL:-https://vox.launcher.maagosti.fr}
	git fetch -q origin main
	[ "$(git rev-parse HEAD)" = "$(git rev-parse origin/main)" ] || { echo "main is not origin/main: pull (or push) first." >&2; exit 1; }
	protocol=$(sed -n 's/.*PROTOCOL_VERSION = \([0-9]*\);.*/\1/p' includes/Protocol.hpp)
	last=$(curl -fsS "$url/versions.txt" | tail -n 1 | cut -d' ' -f1)
	[[ $last =~ ^1\.[0-9]+\.[0-9]+$ ]] || { echo "Cannot read the last version from $url/versions.txt." >&2; exit 1; }
	if [ "${last%.*}" = "1.$protocol" ]; then version="1.$protocol.$(( ${last##*.} + 1 ))"; else version="1.$protocol.0"; fi
	[ -n "$(scripts/changelog-section.sh "$log" next | grep '[^[:space:]]' || true)" ] \
		|| { echo "[next] in $log is empty: write what v$version changes for players first." >&2; exit 1; }
	start=$(git rev-parse HEAD)
	sed -i "s/^\[next\]$/[next]\n\n[v$version]/" "$log"
	git commit -q -m "Release v$version" -- "$log"
	git tag -a "v$version" -m "Release v$version"
	if ! git push --atomic origin HEAD "v$version"; then
		git tag -d "v$version" > /dev/null; git reset -q --hard "$start"
		echo "Push failed: back to $(git rev-parse --short "$start"), nothing released." >&2; exit 1
	fi
	echo "Pushed v$version. The server publishes it and restarts on it within a few minutes:"
	echo "  $url/deploy.log"
	exit 0
fi

make ft_vox-windows.zip "$launcher"
protocol=$(sed -n 's/.*PROTOCOL_VERSION = \([0-9]*\);.*/\1/p' includes/Protocol.hpp)
version=$(DRY_RUN=1 scripts/publish-update.sh "$dist" "$updates" "$protocol")
if [ -z "$version" ]; then
	scripts/publish-update.sh "$dist" "$updates" "$protocol" "$launcher"
	exit 0
fi
notes=$(mktemp)
scripts/changelog-section.sh "$log" next > "$notes"
if ! grep -q '[^[:space:]]' "$notes"; then
	rm -f "$notes"
	echo "[next] in $log is empty: write what v$version changes for players first." >&2
	exit 1
fi

start=$(git rev-parse HEAD)
tag="v$version"
backup=$(mktemp -d)
for f in versions.txt manifest.txt; do [ -f "$updates/$f" ] && cp -p "$updates/$f" "$backup/"; done
pushed=0
rollback() {
	if [ "$pushed" = 0 ]; then
		echo "Publish failed: back to $(git rev-parse --short "$start"), v$version not published." >&2
		for f in versions.txt manifest.txt; do
			if [ -f "$backup/$f" ]; then cp -p "$backup/$f" "$updates/.$f.tmp" && mv "$updates/.$f.tmp" "$updates/$f"
			else rm -f "$updates/$f"; fi
		done
		rm -f "$updates/versions/$version.txt" "$updates/versions/$version.md"
		git tag -d "$tag" > /dev/null 2>&1 || true
		git reset -q --soft "$start"
		git checkout -q "$start" -- "$log"
	fi
	rm -rf "$backup" "$notes"
}
trap rollback EXIT
trap 'exit 1' INT TERM

sed -i "s/^\[next\]$/[next]\n\n[v$version]/" "$log"
git commit -q -m "Release v$version" -- "$log"
git tag -a "$tag" -m "Release v$version"
NOTES=$notes scripts/publish-update.sh "$dist" "$updates" "$protocol" "$launcher"
[ "$(tail -n 1 "$updates/versions.txt" | cut -d' ' -f1)" = "$version" ] || { echo "The server lists another version than v$version." >&2; exit 1; }
git push --atomic origin HEAD "$tag"
pushed=1
echo "Released v$version: published, committed and tagged ($tag), pushed."
