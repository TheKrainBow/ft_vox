#!/usr/bin/env bash
# Publishes a Windows build for ft_vox-launcher.exe (launcher/Update.hpp):
#   publish-update.sh <build folder> <updates folder> <protocol> [launcher exe]
# Versions are 1.<protocol>.<patch> (includes/Version.hpp). The patch goes up when a
# file changed under the same protocol, and restarts at 0 with a new protocol.
# The updates folder keeps every version:
#   files/<sha256>       each file once (never deleted: any version may fetch it)
#   versions/<v>.txt     the manifest of version <v>
#   versions.txt         "<v> <date>" per line, oldest first
#   manifest.txt         the latest manifest, for launchers older than versions.txt
#   ft_vox-launcher.exe, launcher.txt   the launcher and its sha256 (self-update)
# version.txt (in the build folder, then listed by the manifest) tells the game its
# version. Index and manifests are replaced in one rename each: a launcher never
# sees half of a version.
# NOTES=<file>: the players' notes of this version (CHANGELOG.md), served as
# versions/<v>.md (versions/snapshot-<branch>.md for a snapshot), shown by the launcher.
# DRY_RUN=1: prints the version this build would publish (nothing if no file
# changed) and writes nothing. scripts/release.sh (make publish) runs it first.
#
# Snapshots (make snapshot, scripts/snapshot.sh), one per branch: with SNAPSHOT="<date>
# <branch> <commit>", the build replaces that branch's snapshot instead of making a version:
#   versions/snapshot-<branch, '/' as '+'>.txt   its manifest (and .md, its notes)
#   snapshots.txt   "<protocol> <date> <branch> <commit>" per snapshot (launcher/Update.hpp)
# versions.txt and manifest.txt stay as they are. Taken down by
#   publish-update.sh --delete-snapshot <updates folder> <branch>   (the git branch may be gone)
#   publish-update.sh --delete-all-snapshots <updates folder>
# Each also drops the single snapshot of before (snapshot.txt), then deletes the files/
# no manifest lists.
set -euo pipefail

# files/ that no manifest lists any more: a replaced or deleted snapshot's.
collect() {
	local keep
	keep=$(mktemp)
	cat "$out"/versions/*.txt "$out/manifest.txt" 2>/dev/null | sed -n 's/^file \([0-9a-f]*\) .*/\1/p' | LC_ALL=C sort -u > "$keep" || true
	[ -s "$keep" ] || { rm -f "$keep"; return 0; } # no manifest read: keep everything
	ls "$out/files" | grep -xE '[0-9a-f]{64}' | LC_ALL=C sort | LC_ALL=C comm -23 - "$keep" | while IFS= read -r hash; do
		rm -f "$out/files/$hash"
	done || true
	rm -f "$keep"
}

# The launcher only lists a branch made of these (update::parseSnapshot); they also keep
# its manifest's name inside versions/.
validBranch() { [[ $1 =~ ^[A-Za-z0-9._/-]{1,64}$ ]] || { echo "Branch name $1: letters, digits, . _ / - only (64 at most)." >&2; exit 1; }; }

# snapshots.txt without <branch>'s line, plus <line> if given; one rename.
listSnapshots() {
	local branch=$1 line=${2:-} list="$out/.snapshots.tmp"
	{ awk -v b="$branch" '$3 != b' "$out/snapshots.txt" 2>/dev/null || true; [ -z "$line" ] || echo "$line"; } > "$list"
	chmod 644 "$list"
	mv "$list" "$out/snapshots.txt"
}

if [ "${1:-}" = --delete-snapshot ] || [ "${1:-}" = --delete-all-snapshots ]; then
	out=$2
	rm -f "$out/snapshot.txt" "$out/versions/snapshot.txt" "$out/versions/snapshot.md" # the single snapshot of before
	if [ "$1" = --delete-all-snapshots ]; then
		rm -f "$out/snapshots.txt" # first: launchers stop listing them
		rm -f "$out"/versions/snapshot-*.txt "$out"/versions/snapshot-*.md
		echo "All snapshots deleted from $out"
	else
		branch=${3:-}
		validBranch "$branch"
		name="snapshot-${branch//\//+}"
		if ! awk -v b="$branch" '$3 == b { found = 1 } END { exit !found }' "$out/snapshots.txt" 2>/dev/null \
			&& [ ! -f "$out/versions/$name.txt" ]; then
			echo "No snapshot of $branch in $out" >&2
			exit 1
		fi
		listSnapshots "$branch"
		rm -f "$out/versions/$name.txt" "$out/versions/$name.md"
		echo "Snapshot of $branch deleted from $out"
	fi
	collect
	exit 0
fi

dist=$1
out=$2
protocol=$3
launcher=${4:-}

[ -n "${DRY_RUN:-}" ] || mkdir -p "$out/files" "$out/versions"
lines=$(mktemp)
tmp="$out/.publish.tmp" # same folder as its targets: each mv below is one rename
trap 'rm -f "$lines" "$tmp"' EXIT

# Copies NOTES to versions/<name>.md, before the index lists <name>; without NOTES, a
# replaced snapshot's old notes go.
notes() {
	if [ -n "${NOTES:-}" ]; then
		cp "$NOTES" "$tmp"
		chmod 644 "$tmp"
		mv "$tmp" "$out/versions/$1.md"
	else
		rm -f "$out/versions/$1.md"
	fi
}

# Adds a file of the build to files/ and prints its manifest line.
entry() {
	local path=$1 hash size
	hash=$(sha256sum "$dist/$path" | cut -d' ' -f1)
	size=$(stat -c %s "$dist/$path")
	if [ -z "${DRY_RUN:-}" ] && [ ! -f "$out/files/$hash" ]; then
		cp "$dist/$path" "$out/files/$hash.tmp"
		mv "$out/files/$hash.tmp" "$out/files/$hash"
	fi
	echo "file $hash $size $path"
}

rm -f "$dist/version.txt"
(cd "$dist" && find . -type f | sed 's|^\./||' | LC_ALL=C sort) | while IFS= read -r path; do entry "$path"; done > "$lines"

last=$(tail -n 1 "$out/versions.txt" 2>/dev/null | cut -d' ' -f1 || true)
unchanged=
if [ -n "$last" ] && [ "${last%.*}" = "1.$protocol" ] \
	&& [ "$(grep '^file ' "$out/versions/$last.txt" | grep -v ' version.txt$')" = "$(cat "$lines")" ]; then
	unchanged=1
elif [ -n "$last" ] && [ "${last%.*}" = "1.$protocol" ]; then
	version="1.$protocol.$(( ${last##*.} + 1 ))"
else
	version="1.$protocol.0"
fi
if [ -n "${DRY_RUN:-}" ]; then
	[ -n "$unchanged" ] || echo "$version"
	exit 0
fi

if [ -n "${SNAPSHOT:-}" ]; then
	branch=$(echo "$SNAPSHOT" | cut -d' ' -f2)
	validBranch "$branch"
	name="snapshot-${branch//\//+}"
	notes "$name"
	echo snapshot > "$dist/version.txt" # the game shows 1.<protocol>.dev (includes/Version.hpp)
	entry version.txt >> "$lines"
	{ echo "version 0"; LC_ALL=C sort -k4 "$lines"; } > "$tmp"
	chmod 644 "$tmp"
	mv "$tmp" "$out/versions/$name.txt"
	listSnapshots "$branch" "$protocol $SNAPSHOT"
	rm -f "$out/snapshot.txt" "$out/versions/snapshot.txt" "$out/versions/snapshot.md" # the single snapshot of before
	collect
	echo "Published snapshot $SNAPSHOT ($(wc -l < "$lines") files) to $out"
elif [ -n "$unchanged" ]; then
	echo "No file changed: still version $last"
	echo "$last" > "$dist/version.txt"
else
	notes "$version"
	echo "$version" > "$dist/version.txt"
	entry version.txt >> "$lines"
	sorted=$(LC_ALL=C sort -k4 "$lines")
	# The old launcher's counter, kept so it still updates (and gets version.txt).
	counter=$(sed -n 's/^version \([0-9][0-9]*\)$/\1/p' "$out/manifest.txt" 2>/dev/null || true)
	{ echo "version $(( ${counter:-0} + 1 ))"; echo "$sorted"; } > "$tmp"
	chmod 644 "$tmp"
	cp "$tmp" "$out/versions/$version.txt"
	mv "$tmp" "$out/manifest.txt"
	{ cat "$out/versions.txt" 2>/dev/null || true; echo "$version $(date -u +%Y-%m-%d)"; } > "$tmp"
	chmod 644 "$tmp"
	mv "$tmp" "$out/versions.txt"
	echo "Published version $version ($(wc -l < "$lines") files) to $out"
fi
if [ -n "$launcher" ]; then
	cp "$launcher" "$out/ft_vox-launcher.exe.tmp"
	mv "$out/ft_vox-launcher.exe.tmp" "$out/ft_vox-launcher.exe"
	# Installed launchers update themselves when this hash is not their own.
	sha256sum "$launcher" | cut -d' ' -f1 > "$out/.launcher.txt.tmp"
	chmod 644 "$out/.launcher.txt.tmp"
	mv "$out/.launcher.txt.tmp" "$out/launcher.txt"
fi
