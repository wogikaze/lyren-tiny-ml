#!/bin/bash
# usage: ROOT=<lyren checkout> bash tools/build.sh [digit|reading|voice]...
set -euo pipefail
ROOT=$(cd "$ROOT" && pwd)
tools=$(dirname "$(cat "$ROOT/.work/boot-path")")/workspace-tools
graph=$(cd "${GRAPH:-$ROOT/.work/release/coda+graph}" && pwd)
std="$ROOT/lyren/std/next"
tmp=$(mktemp -d)
cd "$(dirname "$0")/.."
trap 'rm -rf "$tmp"' EXIT

fail() {
  echo "$1: $(head -c 200 "$2")" >&2
  exit 1
}

# unit <name> <pages> <pages of the host> <root> <module>...
# The prover answers the first questions of a unit only, so the order counts.
unit() {
  local name=$1 pages=$2 window=$3 root=src/$4.lyr files=() t="$tmp/$1"
  shift 4
  for file in "$@"; do files+=("src/$file.lyr"); done
  node tools/bundle.mjs "$root" "$std/num.lyr" "$std/num/shortest.lyr" "$std/num/exact_f64.lyr" \
    "$std/num/lemire.lyr" "$std/num/f64.lyr" "${files[@]}" > "$t.unit"
  echo "$name: $(wc -c < "$t.unit") bytes of source"
  (printf I; cat "$t.unit") | "$tools/lsp_parse" > "$t.tree" || fail parse "$t.tree"
  (printf M; cat "$t.tree") | "$tools/lsp_check" > "$t.marks" || fail check "$t.marks"
  (printf C; cat "$t.marks" "$t.tree") | "$tools/lsp_settle" > "$t.result" ||
    fail settle "$t.result"
  cat "$t.marks" "$t.tree" | "$tools/next_coda" > "$t.cw" || fail next_coda "$t.cw"
  # link.mjs changes the text of the module.
  "$graph/coda_dis" < "$t.cw" > "$t.coda" || fail coda_dis "$t.coda"
  node tools/link.mjs "$t.coda" "$pages" "$window"
  "$graph/coda_asm" < "$t.coda" > "$t.linked" || fail coda_asm "$t.linked"
  # All passes, also those that compute loops in lanes. A large module needs more than one
  # request, and the answer to the others is the next request.
  (echo "all lanes"; cat "$t.linked") > "$t.optimized"
  while [[ $(head -c 5 "$t.optimized" | tr -d '\0') == @("some "|"all l") ]]; do
    (printf 'wide '; cat "$t.optimized") > "$t.request"
    "$tools/optimize" < "$t.request" > "$t.optimized" || fail optimize "$t.optimized"
  done
  "$graph/compile" < "$t.optimized" > "$t.wasm" || fail compile "$t.wasm"
  wasm-validate --enable-tail-call "$t.wasm"
  cp "$t.wasm" "wasm/$name.wasm"
}

digit() { unit digit 32 1 digit memory; }
# A text needs both of the next two. In one unit they have about 2,000 nodes more than
# the 32,760 that the parser takes.
reading() {
  unit reading 64 4 read memory scalar codec dictionary reading spelling phones
}
voice() {
  unit voice 2048 96 speak memory scalar codec dictionary reading prior model \
    kernels vocoder acoustic
}

(( $# )) || set -- digit reading voice
for name in "$@"; do "$name"; done
node tools/sizes.mjs
