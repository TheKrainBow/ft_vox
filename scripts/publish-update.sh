#!/usr/bin/env bash
# Publishes a Windows build for ft_vox-launcher.exe (launcher/Update.hpp):
#   publish-update.sh <build folder> <updates folder> [launcher exe]
# Each file goes to <updates>/files/<sha256> (kept: older launchers may still
# fetch them), then manifest.txt is replaced in one rename, so a launcher never
# sees half an update. The version goes up only when a file changed.
set -euo pipefail
dist=$1
out=$2
launcher=${3:-}

mkdir -p "$out/files"
previous=$(sed -n 's/^version \([0-9][0-9]*\)$/\1/p' "$out/manifest.txt" 2>/dev/null || true)
previous=${previous:-0}
lines=$(mktemp)
next="$out/.manifest.tmp" # same folder as manifest.txt: the mv below is one rename
trap 'rm -f "$lines" "$next"' EXIT

(cd "$dist" && find . -type f | sed 's|^\./||' | LC_ALL=C sort) | while IFS= read -r path; do
	hash=$(sha256sum "$dist/$path" | cut -d' ' -f1)
	size=$(stat -c %s "$dist/$path")
	if [ ! -f "$out/files/$hash" ]; then
		cp "$dist/$path" "$out/files/$hash.tmp"
		mv "$out/files/$hash.tmp" "$out/files/$hash"
	fi
	echo "file $hash $size $path"
done > "$lines"

if [ -f "$out/manifest.txt" ] && [ "$(grep '^file ' "$out/manifest.txt")" = "$(cat "$lines")" ]; then
	echo "No file changed: still version $previous"
else
	version=$((previous + 1))
	{ echo "version $version"; cat "$lines"; } > "$next"
	chmod 644 "$next"
	mv "$next" "$out/manifest.txt"
	echo "Published version $version ($(wc -l < "$lines") files) to $out"
fi
if [ -n "$launcher" ]; then
	cp "$launcher" "$out/ft_vox-launcher.exe.tmp"
	mv "$out/ft_vox-launcher.exe.tmp" "$out/ft_vox-launcher.exe"
fi
