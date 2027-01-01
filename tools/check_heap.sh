#!/bin/sh
# check_heap.sh LIBRARY... : third-party code and the modules around it get all
# memory from the host. None of these archives may call the C heap itself.
set -eu
status=0
for lib in "$@"; do
    [ -f "$lib" ] || { echo "$lib: not there"; exit 1; }
    bad=$("${NM:-nm}" "$lib" 2>/dev/null |
        awk 'NF == 2 && $1 == "U" { sub(/^_/, "", $2); print $2 }' | sort -u |
        grep -xE 'malloc|calloc|realloc|reallocf?|free|strdup|strndup|aligned_alloc|posix_memalign' || true)
    [ -z "$bad" ] || { echo "$lib calls the C heap:" $bad; status=1; }
done
exit $status
