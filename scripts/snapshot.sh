#!/usr/bin/env bash
# make snapshot [BRANCH=<branch>]: builds the Windows game and publishes it as the
# launcher's one snapshot (scripts/publish-update.sh), with this checkout's launcher.
#   snapshot.sh <updates folder> [branch]
# Without a branch: the current commit (uncommitted changes refused). With one: that
# local branch, built in a temporary worktree that borrows this checkout's fetched deps.
set -euo pipefail
updates=$1
branch=${2:-}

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
SNAPSHOT="$(date -u +%Y-%m-%d) $branch $commit" scripts/publish-update.sh "$src/dist_win/ft_vox" "$updates" "$protocol" ft_vox-launcher.exe
