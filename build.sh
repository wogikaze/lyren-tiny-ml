#!/bin/bash
set -euo pipefail
tools=$(dirname "$(cat "$ROOT/.work/boot-path")")/workspace-tools
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
for name in "$@"; do
  (printf I; cat "$name.lyr") | "$tools/lsp_parse" > "$tmp/tree"
  (printf M; cat "$tmp/tree") | "$tools/lsp_check" > "$tmp/marks"
  (printf C; cat "$tmp/marks" "$tmp/tree") | "$tools/lsp_settle" | tee "$tmp/result"
  grep -q '^accepted' "$tmp/result"
  cat "$tmp/marks" "$tmp/tree" | "$tools/next_coda" > "$tmp/module" || { head -c 200 "$tmp/module"; exit 1; }
  (echo "write inline inline jumps fold dead"; cat "$tmp/module") | "$ROOT/.work/release/coda+graph/optimize" > "$tmp/optimized"
  "$ROOT/.work/release/coda+graph/compile" < "$tmp/optimized" > "$name.wasm"
  wasm-validate --enable-tail-call "$name.wasm"
done

# Link the two modules through the same WebAssembly.Memory.
if [[ " $* " == *" voice "* ]]; then
  wasm2wat --enable-tail-call voice.wasm |
    sed -E '/^  \(memory /d; 0,/^  \(func /s/^  \(func /  (import "env" "memory" (memory 1))\n  (func /' |
    wat2wasm --enable-tail-call - -o voice.wasm
  flags=(--target=wasm32-unknown-unknown -mbulk-memory -std=c++20 -Oz -fno-exceptions -fno-rtti
         -nostdlib -Wl,--no-entry -Wl,--allow-undefined -Wl,--strip-all -DAWA_WASM)
  clang++ "${flags[@]}" -Wl,--import-memory src/awa_tts.cpp -o acoustic.wasm
  clang++ "${flags[@]}" -DG2P_STANDALONE src/awa_g2p.cpp -o g2p.wasm
fi
node sizes.mjs
