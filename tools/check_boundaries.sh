#!/bin/sh
# Dependency boundaries: Core stays standalone, applications see only abi/ and sdk/,
# modules no operating system.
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
        grep -vE "^<($2)>([[:space:]]|$|/\*)|^\"($3)\"([[:space:]]|$|/\*)|^CARTOS_MINIZ_[CH]$" || true)
    [ -z "$bad" ] || { echo "$1: include not allowed: $bad"; return 1; }
}

names() { # names FILE nm-type-class
    "$nm" "$1" | awk -v c="$2" -v u="$prefix" 'NF >= 2 && $(NF-1) ~ c { sub(u, "", $NF); print $NF }' | sort -u
}

abi_headers=$(cd abi/include && ls | tr '\n' '|' | sed 's/|$//; s/\./\\./g')
sdk_headers=$(find sdk -name '*.h' -exec basename {} \; 2>/dev/null | sort -u | tr '\n' '|' | sed 's/|$//; s/\./\\./g')
sdk_incs=$(find sdk -type d -name include 2>/dev/null | sort -u | sed 's/^/-I/' | tr '\n' ' ')
core_headers=$(ls core/include core/src | grep '\.h$' | tr '\n' '|' | sed 's/|$//; s/\./\\./g')
std='stdbool\.h|stddef\.h|stdint\.h|string\.h'

# Modules own no thread, file or window: those come from ports/. Of the engines
# only ibreader, inkbook and libweread put their headers in a directory.
module_source_ok() {
    includes_ok "$1" "$std|stdlib\.h|limits\.h|math\.h|stdatomic\.h" "((reader|ikb|weread)/)?[^/\"]+\.h"
}
core_source_ok() { includes_ok "$1" "$std" "$abi_headers|$core_headers"; }

app_header_ok() {
    local_headers=$(find "$(dirname "$1")" -maxdepth 1 -name '*.h' -exec basename {} \; 2>/dev/null |
        sort -u | tr '\n' '|' | sed 's/|$//; s/\./\\./g')
    includes_ok "$1" "$std" "$abi_headers${sdk_headers:+|$sdk_headers}${local_headers:+|$local_headers}${2:+|$2}"
}

# app_source_ok FILE EXTRA_DEFINED_SYMBOLS
app_source_ok() {
    app_header_ok "$1" || return 1
    obj="$tmp/$(echo "$1" | tr '/' '_').o"
    # shellcheck disable=SC2086
    "$cc" $flags -Iabi/include $sdk_incs -c "$1" -o "$obj" || return 1
    bad=$(names "$obj" '^U$' | grep -vxE "$guest|$libc${2:+|$2}" || true)
    [ -z "$bad" ] || { echo "$1: symbol not allowed: $bad"; return 1; }
    bad=$(names "$obj" '^[BbCDdGg]$')
    [ -z "$bad" ] || { echo "$1: writable global or static: $bad"; return 1; }
}

# app_unit_ok DIR EXTRA_DEFINED_SYMBOLS
# Checks every header and C source in DIR as one unit: intra-unit cross-file
# calls and private headers stay allowed while Core/libc leaks are caught.
app_unit_ok() {
    u_dir=$1
    u_extra=${2:-}
    u_hdrs=$(find "$u_dir" -name '*.h' -exec basename {} \; 2>/dev/null |
        sort -u | tr '\n' '|' | sed 's/|$//; s/\./\\./g')
    u_incs=$(find "$u_dir" -name '*.h' -exec dirname {} \; 2>/dev/null |
        sort -u | sed 's/^/-I/' | tr '\n' ' ')
    u_allowed="$abi_headers${sdk_headers:+|$sdk_headers}${u_hdrs:+|$u_hdrs}"

    for u_f in $(find "$u_dir" -name '*.h' 2>/dev/null | sort); do
        includes_ok "$u_f" "$std" "$u_allowed" || return 1
    done

    u_objs=""
    u_def="$tmp/unit_def_$(echo "$u_dir" | tr '/.' '__').sym"
    : > "$u_def"
    u_count=0
    for u_f in $(find "$u_dir" -name '*.c' 2>/dev/null | sort); do
        includes_ok "$u_f" "$std" "$u_allowed" || return 1
        u_obj="$tmp/$(echo "$u_f" | tr '/' '_').o"
        # shellcheck disable=SC2086
        "$cc" $flags -Iabi/include $sdk_incs $u_incs -c "$u_f" -o "$u_obj" || return 1
        u_bad=$(names "$u_obj" '^[BbCDdGg]$')
        [ -z "$u_bad" ] || { echo "$u_f: writable global or static: $u_bad"; return 1; }
        names "$u_obj" '^[TRS]$' >> "$u_def"
        u_objs="$u_objs $u_obj"
        u_count=$((u_count + 1))
    done

    u_syms=$(sort -u "$u_def" | tr '\n' '|' | sed 's/|$//')
    for u_obj in $u_objs; do
        u_bad=$(names "$u_obj" '^U$' | grep -vxE "$guest|$libc${u_extra:+|$u_extra}${u_syms:+|$u_syms}" || true)
        [ -z "$u_bad" ] || { echo "$u_dir: symbol not allowed: $u_bad"; return 1; }
    done
    LAST_UNIT_SYMS=$u_syms
    LAST_UNIT_COUNT=$u_count
}

expect_reject() { # expect_reject REASON CHECK FILE
    if out=$("$2" "$3" 2>&1); then
        echo "self-test failed: $3 was accepted"; exit 1
    fi
    case "$out" in *"$1"*) ;; *) echo "self-test failed: $3: expected '$1', got: $out"; exit 1 ;; esac
}

app_source_ok tests/boundaries/app_good.c
app_header_ok tests/boundaries/multi_good/part.h
app_unit_ok tests/boundaries/multi_good ""
expect_reject 'include not allowed' app_source_ok tests/boundaries/app_bad_include.c
expect_reject 'include not allowed' app_header_ok tests/boundaries/multi_bad_hdr/bad.h
expect_reject 'include not allowed' app_unit_ok tests/boundaries/multi_bad_hdr
expect_reject 'symbol not allowed' app_source_ok tests/boundaries/app_bad_symbol.c
expect_reject 'writable global' app_source_ok tests/boundaries/app_bad_global.c
expect_reject 'include not allowed' core_source_ok tests/boundaries/core_bad_include.c
expect_reject 'include not allowed' module_source_ok tests/boundaries/module_bad_include.c
echo "Boundary self-test passed"

for f in core/src/*.[ch] core/include/*.h; do core_source_ok "$f"; done
for f in abi/include/*.h; do includes_ok "$f" "$std" "$abi_headers"; done

for f in $(find modules -name '*.[ch]' | sort); do module_source_ok "$f"; done

# The port for all ESP32 devices knows no board and no product.
bad=$(grep -nE 'eink_bsp|bsp_[a-z]+\.h|CONFIG_EINK|cardputer|GPIO_NUM' ports/esp32/* || true)
[ -z "$bad" ] || { echo "ports/esp32 depends on a board: $bad"; exit 1; }
# The one for electronic paper knows the public headers of eink_bsp and no board.
bad=$(grep -nE '#[[:space:]]*include[[:space:]]*"(boards|drivers|main|ui)/|CONFIG_|cardputer|metalio|epdiy|ssd1677|GPIO_NUM' \
    ports/esp32_eink/* || true)
[ -z "$bad" ] || { echo "ports/esp32_eink depends on a board: $bad"; exit 1; }

# SDK sources may call each other; applications may call the SDK.
app_unit_ok sdk ""
sdk_syms=$LAST_UNIT_SYMS
count=$LAST_UNIT_COUNT
for d in apps tests/headless/apps; do
    [ -d "$d" ] || continue
    for f in $(find "$d" -maxdepth 1 -name '*.h' 2>/dev/null | sort); do
        app_header_ok "$f"
    done
    for f in $(find "$d" -maxdepth 1 -name '*.c' 2>/dev/null | sort); do
        app_source_ok "$f" "$sdk_syms"
        count=$((count + 1))
    done
    for sub in $(find "$d" -mindepth 1 -maxdepth 1 -type d 2>/dev/null | sort); do
        app_unit_ok "$sub" "$sdk_syms"
        count=$((count + LAST_UNIT_COUNT))
    done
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
