#!/bin/sh
# Dependency boundaries: Core stays standalone, applications see only abi/ and sdk/.
# The fixtures in tests/boundaries prove that each rule still catches a violation.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d "${TMPDIR:-/tmp}/cartos-bounds.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
trap 'exit 1' HUP INT TERM

cc=${CC:-cc}
nm=${NM:-nm}
flags="-std=c11 -O0 -fno-stack-protector -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -Wall -Wextra -Werror"
# ELF position-independent code files relocated constants under .data.rel.ro.
# Mach-O prefixes every C symbol with an underscore.
if [ "$(uname -s)" = Darwin ]; then prefix='^_'; else prefix='^$'; flags="$flags -fno-pic -fno-pie"; fi

guest='cart_svc_bind|cart_svc_call|cart_svc_start|cart_handle_drop|cart_blob_read|cart_launch_app|cart_log_msg'
libc='memcpy|memset|memmove|memcmp|memchr|strlen|strcmp|strncmp|bzero'

# includes_ok FILE ALLOWED_SYSTEM ALLOWED_QUOTED
includes_ok() {
    bad=$(sed -n 's/^[[:space:]]*#[[:space:]]*include[[:space:]]*//p' "$1" |
        grep -vE "^<($2)>|^\"($3)\"" || true)
    [ -z "$bad" ] || { echo "$1: include not allowed: $bad"; return 1; }
}

names() { # names FILE nm-type-class
    "$nm" "$1" | awk -v c="$2" -v u="$prefix" 'NF >= 2 && $(NF-1) ~ c { sub(u, "", $NF); print $NF }' | sort -u
}

abi_headers=$(cd abi/include && ls | tr '\n' '|' | sed 's/|$//; s/\./\\./g')
sdk_headers=$(find sdk -name '*.h' -exec basename {} \; 2>/dev/null | tr '\n' '|' | sed 's/|$//; s/\./\\./g')
sdk_incs=$(find sdk -type d -name include 2>/dev/null | sed 's/^/-I/' | tr '\n' ' ')
core_headers=$(ls core/include core/src | grep '\.h$' | tr '\n' '|' | sed 's/|$//; s/\./\\./g')
std='stdbool\.h|stddef\.h|stdint\.h|string\.h'

core_source_ok() { includes_ok "$1" "$std" "$abi_headers|$core_headers"; }

# app_source_ok FILE EXTRA_DEFINED_SYMBOLS
app_source_ok() {
    local_headers=$(cd "$(dirname "$1")" && ls | grep '\.h$' | tr '\n' '|' | sed 's/|$//; s/\./\\./g')
    includes_ok "$1" "$std" "$abi_headers${sdk_headers:+|$sdk_headers}${local_headers:+|$local_headers}" || return 1
    obj="$tmp/$(echo "$1" | tr '/' '_').o"
    # shellcheck disable=SC2086
    "$cc" $flags -Iabi/include $sdk_incs -c "$1" -o "$obj" || return 1
    bad=$(names "$obj" '^U$' | grep -vxE "$guest|$libc${2:+|$2}" || true)
    [ -z "$bad" ] || { echo "$1: symbol not allowed: $bad"; return 1; }
    bad=$(names "$obj" '^[BbCDdGg]$')
    [ -z "$bad" ] || { echo "$1: writable global or static: $bad"; return 1; }
}

expect_reject() { # expect_reject REASON CHECK FILE
    if out=$("$2" "$3" 2>&1); then
        echo "self-test failed: $3 was accepted"; exit 1
    fi
    case "$out" in *"$1"*) ;; *) echo "self-test failed: $3: expected '$1', got: $out"; exit 1 ;; esac
}

app_source_ok tests/boundaries/app_good.c
expect_reject 'include not allowed' app_source_ok tests/boundaries/app_bad_include.c
expect_reject 'symbol not allowed' app_source_ok tests/boundaries/app_bad_symbol.c
expect_reject 'writable global' app_source_ok tests/boundaries/app_bad_global.c
expect_reject 'include not allowed' core_source_ok tests/boundaries/core_bad_include.c
echo "Boundary self-test passed"

for f in core/src/*.[ch] core/include/*.h; do core_source_ok "$f"; done
for f in abi/include/*.h; do includes_ok "$f" "$std" "$abi_headers"; done

# SDK sources may call each other; applications may call the SDK.
: > "$tmp/sdk.sym"
for f in $(find sdk -name '*.c' 2>/dev/null); do
    # shellcheck disable=SC2086
    "$cc" $flags -Iabi/include $sdk_incs -c "$f" -o "$tmp/sdk.o"
    names "$tmp/sdk.o" '^[TRS]$' >> "$tmp/sdk.sym"
done
sdk_syms=$(tr '\n' '|' < "$tmp/sdk.sym" | sed 's/|$//')
count=0
for f in $(find sdk apps tests/headless/apps -name '*.c' 2>/dev/null); do
    app_source_ok "$f" "$sdk_syms"
    count=$((count + 1))
done

cmake -S . -B "$tmp/core" -DCARTOS_BUILD_CORE_ONLY=ON -DBUILD_TESTING=OFF \
    -DCMAKE_C_FLAGS="-U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0" > "$tmp/cmake.log" 2>&1 &&
    cmake --build "$tmp/core" >> "$tmp/cmake.log" 2>&1 || { cat "$tmp/cmake.log"; exit 1; }
"$nm" "$tmp/core/core/libcartos.a" > "$tmp/core.nm" 2>/dev/null
awk -v u="$prefix" 'NF >= 3 && $(NF-1) ~ /^[A-TV-Z]$/ { sub(u, "", $NF); print $NF }' "$tmp/core.nm" | sort -u > "$tmp/core.def"
bad=$(awk -v u="$prefix" 'NF >= 2 && $(NF-1) == "U" { sub(u, "", $NF); print $NF }' "$tmp/core.nm" | sort -u |
    grep -vxFf "$tmp/core.def" | grep -vxE "$libc|__stack_chk_(fail|guard)|_GLOBAL_OFFSET_TABLE_" || true)
[ -z "$bad" ] || { echo "libcartos.a needs external symbols: $bad"; exit 1; }
echo "Boundaries hold: standalone Core, $count application and SDK sources"
