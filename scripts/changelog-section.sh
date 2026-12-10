#!/usr/bin/env bash
# Prints the body of one section of CHANGELOG.md, without its blank edges:
#   changelog-section.sh <CHANGELOG.md> <next|v1.x.y>
# Sections start at a line "[next]" or "[v<version>]" (the format of Plan-it's changelog).
set -euo pipefail
[ -f "$1" ] || exit 0
awk -v want="[$2]" '
	/^\[(next|v[0-9][0-9.]*)\]$/ { on = ($0 == want); next }
	on { body[n++] = $0 }
	END {
		first = 0; last = n - 1
		while (first < n && body[first] ~ /^[ \t]*$/) first++
		while (last >= first && body[last] ~ /^[ \t]*$/) last--
		for (i = first; i <= last; i++) print body[i]
	}' "$1"
