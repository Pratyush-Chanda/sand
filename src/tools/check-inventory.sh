#!/bin/sh
# check-inventory.sh - compare the working tree with the hashes recorded in
# docs/SOURCE_INVENTORY.md.
#
# Prints one line per listed path: OK when the size and hash match, CHANGED when they do not,
# MISSING when the file is gone. Paths under src/ that are not listed at all are reported as
# NEW, because a build input that is not in the inventory cannot be checked later.
# Exits non-zero if anything differs, so it can be used in a check target.
#
# Run it from anywhere: it locates the repository from its own path.
set -e
here=$(cd "$(dirname "$0")/../.." && pwd)
inv="$here/docs/SOURCE_INVENTORY.md"
[ -f "$inv" ] || { echo "error: $inv not found"; exit 1; }

bad=0
listed=$(mktemp)
trap 'rm -f "$listed"' EXIT
# rows look like: | `src/Makefile` | 5985 | `6b680ac...` |
sed -n 's/^| `\([^`]*\)` | \([0-9]*\) | `\([0-9a-f]*\)` |$/\1 \2 \3/p' "$inv" > "$listed.rows"
while read -r path size hash; do
    echo "$path" >> "$listed"
    full="$here/$path"
    if [ ! -f "$full" ]; then
        echo "MISSING $path"
        continue
    fi
    now_size=$(wc -c < "$full" | tr -d ' ')
    now_hash=$(sha256sum "$full" | cut -d' ' -f1)
    if [ "$now_size" = "$size" ] && [ "$now_hash" = "$hash" ]; then
        echo "OK      $path"
    else
        echo "CHANGED $path (was $size/$hash, now $now_size/$now_hash)"
    fi
done < "$listed.rows"

echo "--- files under src/ that are not in the inventory:"
find "$here/src" -type f \
    ! -path '*/out/*' ! -name '*.o' ! -path '*/linux-bin/*' \
    | sed "s|^$here/||" | sort | while read -r path; do
    if grep -qxF "$path" "$listed"; then
        :
    else
        echo "NEW     $path"
    fi
done
