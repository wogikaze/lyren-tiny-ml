#!/bin/bash
set -euo pipefail
tools=$(dirname "$(cat "$ROOT/.work/boot-path")")/workspace-tools
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
if (( $# == 0 )); then set -- digit reading voice; fi
for name in "$@"; do
  (printf I; cat "$name.lyr") | "$tools/lsp_parse" > "$tmp/tree"
  (printf M; cat "$tmp/tree") | "$tools/lsp_check" > "$tmp/marks"
  (printf C; cat "$tmp/marks" "$tmp/tree") | "$tools/lsp_settle" | tee "$tmp/result"
  grep -q '^accepted' "$tmp/result"
  cat "$tmp/marks" "$tmp/tree" | "$tools/next_coda" > "$tmp/module" || { head -c 200 "$tmp/module"; exit 1; }
  node link.mjs "$tmp/module"
  (echo "write inline inline jumps fold dead"; cat "$tmp/module") | "$ROOT/.work/release/coda+graph/optimize" > "$tmp/optimized"
  "$ROOT/.work/release/coda+graph/compile" < "$tmp/optimized" > "$name.wasm"
  wasm-validate --enable-tail-call "$name.wasm"
done

node sizes.mjs
