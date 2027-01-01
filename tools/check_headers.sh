#!/bin/sh
# Run from any directory. Set RISCV_CC to the ESP GCC executable to check codegen.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d "${TMPDIR:-/tmp}/cartos-check.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
trap 'exit 1' HUP INT TERM

set -- -O2 -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror \
    -Wframe-larger-than=512 -Icore/include -Icore/src
"${CC:-cc}" -std=c11 "$@" -c tests/test_contracts.c -o "$tmp/contracts.o"
for std in c++11 c++17; do
    "${CXX:-c++}" -std="$std" -x c++ "$@" -c tests/test_contracts.c -o "$tmp/$std.o"
done
"${CC:-cc}" -std=c11 "$@" tests/test_rules.c -o "$tmp/test_rules"
"$tmp/test_rules"
"${CC:-cc}" -std=c11 "$@" -pthread tests/test_memory.c core/src/cart_mem.c -o "$tmp/test_memory"
"$tmp/test_memory"
echo "C11, C++11, C++17, native contracts and memory accounting tests passed"

set -- "$@" -std=c11 -ffreestanding -march=rv32im -mabi=ilp32
if [ -n "${RISCV_CC:-}" ] || command -v riscv32-esp-elf-gcc >/dev/null 2>&1; then
    "${RISCV_CC:-riscv32-esp-elf-gcc}" "$@" -c tests/test_contracts.c -o "$tmp/rv32.o"
    "${RISCV_CC:-riscv32-esp-elf-gcc}" "$@" -fstack-usage -c tests/test_rules.c -o "$tmp/rv32-rules.o"
    "${RISCV_CC:-riscv32-esp-elf-gcc}" "$@" -fstack-usage -c core/src/cart_mem.c -o "$tmp/rv32-memory.o"
    echo "RV32IM ILP32 objects, frame checks and size assertions passed"
else
    clang --target=riscv32-unknown-elf "$@" -fsyntax-only tests/test_contracts.c
    echo "RV32IM ILP32 syntax and size assertions passed (Clang, no codegen)"
fi
