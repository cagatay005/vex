#!/bin/sh
# Prints the CHANGELOG.md section of one version, without its heading, for the
# GitHub release notes. Fails if the version has no section.
#
#   tools/release_notes.sh 1.1.0 [CHANGELOG.md]
set -eu

version="$1"
file="${2:-CHANGELOG.md}"

notes=$(awk -v v="$version" '
    /^## / {
        if (found) exit
        heading = $0
        sub(/^## \[?/, "", heading)  # "## [1.1.0] - date" or "## 1.1.0 - date"
        sub(/[] ].*$/, "", heading)
        if (heading == v) { found = 1; next }
    }
    /^\[[^]]*\]: / { next }           # link definitions at the end of the file
    found { print }
' "$file")

if [ -z "$(printf '%s' "$notes" | tr -d '[:space:]')" ]; then
    echo "release_notes.sh: no section for version $version in $file" >&2
    exit 1
fi
printf '%s\n' "$notes"
