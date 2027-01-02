#!/bin/sh
# Verify Vouch specification, proofs, release gate, and byte-exact Route A C11 oracle header.
set -eu
cd "$(dirname "$0")/.."

if [ -n "${VOUCH_BIN:-}" ]; then
    vouch_bin=$VOUCH_BIN
elif command -v vouch >/dev/null 2>&1; then
    vouch_bin=$(command -v vouch)
elif [ -x "../vouch/target/debug/vouch" ]; then
    vouch_bin="../vouch/target/debug/vouch"
elif [ -x "../vouch/target/release/vouch" ]; then
    vouch_bin="../vouch/target/release/vouch"
else
    echo "error: vouch binary not found (set VOUCH_BIN, put vouch on PATH, or build ../vouch)" >&2
    exit 1
fi

tmp=$(mktemp -d "${TMPDIR:-/tmp}/cartos-vouch.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
trap 'exit 1' HUP INT TERM

"$vouch_bin" gate --config verify/keys/vouch.toml --no-cache

tmp_hdr="$tmp/cart_keys_oracle.h"
"$vouch_bin" export-c verify/keys/specs/keys_rules.vch \
    --decisions verify/keys/decisions \
    --domain verify/keys/domain.toml \
    --target apply_keys_op \
    --oracle apply_keys_op_model \
    --prefix cart_keys_vch \
    --no-sample \
    -o "$tmp_hdr"

if ! cmp -s tests/vouch_gen/cart_keys_oracle.h "$tmp_hdr"; then
    echo "error: tests/vouch_gen/cart_keys_oracle.h is out of sync with vouch export-c" >&2
    diff -u tests/vouch_gen/cart_keys_oracle.h "$tmp_hdr" >&2 || true
    exit 1
fi

echo "Vouch gate and Route A C11 oracle header match verified"
