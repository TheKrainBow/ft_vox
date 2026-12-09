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
set -euo pipefail
dist=$1
out=$2
protocol=$3
launcher=${4:-}

mkdir -p "$out/files" "$out/versions"
lines=$(mktemp)
tmp="$out/.publish.tmp" # same folder as its targets: each mv below is one rename
trap 'rm -f "$lines" "$tmp"' EXIT

# Adds a file of the build to files/ and prints its manifest line.
entry() {
	local path=$1 hash size
	hash=$(sha256sum "$dist/$path" | cut -d' ' -f1)
	size=$(stat -c %s "$dist/$path")
	if [ ! -f "$out/files/$hash" ]; then
		cp "$dist/$path" "$out/files/$hash.tmp"
		mv "$out/files/$hash.tmp" "$out/files/$hash"
	fi
	echo "file $hash $size $path"
}

rm -f "$dist/version.txt"
(cd "$dist" && find . -type f | sed 's|^\./||' | LC_ALL=C sort) | while IFS= read -r path; do entry "$path"; done > "$lines"

last=$(tail -n 1 "$out/versions.txt" 2>/dev/null | cut -d' ' -f1 || true)
if [ -n "$last" ] && [ "${last%.*}" = "1.$protocol" ] \
	&& [ "$(grep '^file ' "$out/versions/$last.txt" | grep -v ' version.txt$')" = "$(cat "$lines")" ]; then
	echo "No file changed: still version $last"
	echo "$last" > "$dist/version.txt"
else
	if [ -n "$last" ] && [ "${last%.*}" = "1.$protocol" ]; then
		version="1.$protocol.$(( ${last##*.} + 1 ))"
	else
		version="1.$protocol.0"
	fi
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
