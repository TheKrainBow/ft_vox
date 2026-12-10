#!/usr/bin/env bash
# make snapshot [BRANCH=<branch>]: builds the Windows game and publishes it as that
# branch's snapshot, replacing its previous one (scripts/publish-update.sh), with this
# checkout's launcher. Its notes are the branch's [next] in CHANGELOG.md.
#   snapshot.sh <updates folder> [branch]
# Without a branch: the current commit (uncommitted changes refused). With one: that
# local branch, built in a temporary worktree that borrows this checkout's fetched deps.
set -euo pipefail
updates=$1
branch=${2:-}

# Without the updates folder (any machine but the server's): push the tag
# snapshot/<branch>, the server's scripts/deploy-tags.sh builds and publishes it.
if [ ! -d "$updates" ]; then
	if [ -z "$branch" ]; then
		git diff --quiet HEAD || { echo "Uncommitted changes: commit them first, a snapshot is a commit." >&2; exit 1; }
		branch=$(git rev-parse --abbrev-ref HEAD)
	fi
	[[ $branch =~ ^[A-Za-z0-9._/-]{1,64}$ ]] || { echo "Branch name $branch: letters, digits, . _ / - only (64 at most)." >&2; exit 1; }
	git push -f origin "$branch^{commit}:refs/tags/snapshot/$branch"
	echo "Pushed snapshot/$branch: published within a few minutes, see ${UPDATES_URL:-https://vox.launcher.maagosti.fr}/deploy.log"
	exit 0
fi

make ft_vox-launcher.exe # this checkout's launcher: it knows snapshots
if [ -z "$branch" ]; then
	git diff --quiet HEAD || { echo "Uncommitted changes: commit them first, a snapshot is a commit." >&2; exit 1; }
	src=$PWD
	branch=$(git rev-parse --abbrev-ref HEAD)
else
	git rev-parse --verify --quiet "$branch^{commit}" > /dev/null || { echo "No branch $branch here." >&2; exit 1; }
	tree=$(mktemp -d)
	src=$tree/ft_vox
	trap 'git worktree remove --force "$src" 2>/dev/null; rm -rf "$tree"' EXIT
	git worktree add --detach "$src" "$branch"
	for dep in glm third_party lib64 includes/GL includes/stb_image.h includes/stb_truetype.hpp includes/miniaudio.h includes/stb_vorbis.c; do
		if [ -e "$dep" ]; then ln -s "$PWD/$dep" "$src/$dep"; fi
	done
fi
# The launcher only shows a snapshot whose branch name it accepts (update::parseSnapshot).
[[ $branch =~ ^[A-Za-z0-9._/-]{1,64}$ ]] || { echo "Branch name $branch: letters, digits, . _ / - only (64 at most)." >&2; exit 1; }
commit=$(git -C "$src" rev-parse --short HEAD)
protocol=$(sed -n 's/.*PROTOCOL_VERSION = \([0-9]*\);.*/\1/p' "$src/includes/Protocol.hpp")

make -C "$src" ft_vox-windows.zip
# Its notes: the branch's [next], what it brings over the last version.
notes=$(mktemp)
scripts/changelog-section.sh "$src/CHANGELOG.md" next > "$notes"
[ -s "$notes" ] || echo "No notes in this branch's [next]." > "$notes"
NOTES=$notes SNAPSHOT="$(date -u +%Y-%m-%d) $branch $commit" scripts/publish-update.sh "$src/dist_win/ft_vox" "$updates" "$protocol" ft_vox-launcher.exe
rm -f "$notes"
