#!/bin/sh
# Run from any directory. Set RISCV_CC to the ESP GCC executable to check codegen,
# and CARTVM_DIR to a cartvm source tree to include the VM runner.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d "${TMPDIR:-/tmp}/cartos-check.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
trap 'exit 1' HUP INT TERM

set -- -O2 -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror \
    -Wframe-larger-than=512 -Iabi/include -Icore/include -Icore/src
"${CC:-cc}" -std=c11 -DCARTOS_CONTRACTS_OBJ_ONLY "$@" -c tests/test_contracts.c -o "$tmp/contracts.o"
for header in abi/include/*.h; do # each stands on its own
    printf '#include "%s"\ntypedef int unit;\n' "$(basename "$header")" > "$tmp/one.c"
    "${CC:-cc}" -std=c11 "$@" -fsyntax-only "$tmp/one.c"
done
for std in c++11 c++17; do
    "${CXX:-c++}" -std="$std" -x c++ -DCARTOS_CONTRACTS_OBJ_ONLY "$@" -c tests/test_contracts.c -o "$tmp/$std.o"
done
for src in core/src/cart_mem.c core/src/cart_handle.c core/src/cart_event.c \
           core/src/cart_async.c core/src/cart_preflight.c core/src/cart_host.c; do
    "${CC:-cc}" -std=c11 "$@" -c "$src" -o "$tmp/$(basename "$src").o"
done
"${CC:-cc}" -std=c11 "$@" tests/test_rules.c -o "$tmp/test_rules"
"$tmp/test_rules"
"${CC:-cc}" -std=c11 "$@" -pthread tests/test_memory.c core/src/cart_mem.c -o "$tmp/test_memory"
"$tmp/test_memory"
echo "C11, C++11, C++17, Core objects, native contracts and memory tests passed"

set -- "$@" -std=c11 -ffreestanding -march=rv32im -mabi=ilp32
if [ -n "${RISCV_CC:-}" ] || command -v riscv32-esp-elf-gcc >/dev/null 2>&1; then
    "${RISCV_CC:-riscv32-esp-elf-gcc}" -DCARTOS_CONTRACTS_OBJ_ONLY "$@" -c tests/test_contracts.c -o "$tmp/rv32.o"
    "${RISCV_CC:-riscv32-esp-elf-gcc}" "$@" -fstack-usage -c tests/test_rules.c -o "$tmp/rv32-rules.o"
    for src in core/src/cart_mem.c core/src/cart_handle.c core/src/cart_event.c \
               core/src/cart_async.c core/src/cart_preflight.c core/src/cart_host.c; do
        "${RISCV_CC:-riscv32-esp-elf-gcc}" "$@" -fstack-usage -c "$src" -o "$tmp/rv32-$(basename "$src").o"
    done
    # Of the modules those that need nothing but the C library.
    for src in runtime/*/*.c modules/mod_catalog/*.c modules/mod_audio/*.c modules/ui_surface/*.c modules/mod_timer/*.c modules/mod_files/*.c modules/mod_settings/*.c modules/mod_wifi/*.c profiles/*.c sdk/*/*.c; do
        [ "$src" != modules/mod_audio/mp3_dec.c ] || continue # minimp3 and its large frame
        "${RISCV_CC:-riscv32-esp-elf-gcc}" "$@" -Iruntime/native -Iruntime/static_loader \
            -Iruntime/cart_loader -Imodules/include -Imodules/mod_catalog -Iprofiles \
            -Isdk/catalog/include -Isdk/file_picker/include -Isdk/ui_builder/include \
            -Isdk/reader_ui/include -c "$src" -o "$tmp/rv32-$(basename "$src").o"
    done
    if [ -n "${CARTVM_DIR:-}" ]; then
        "${RISCV_CC:-riscv32-esp-elf-gcc}" "$@" -Iruntime/cart_loader -I"$CARTVM_DIR/include" \
            -c runtime/runners/rv32vm/rv32vm_runner.c -o "$tmp/rv32-rv32vm_runner.o"
    fi
    echo "RV32IM ILP32 Core, runtime, catalog, profile and SDK objects, frames and sizes passed"
else
    clang --target=riscv32-unknown-elf -DCARTOS_CONTRACTS_OBJ_ONLY "$@" -fsyntax-only tests/test_contracts.c
    echo "RV32IM ILP32 syntax and size assertions passed (Clang, no codegen)"
fi
