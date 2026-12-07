#!/bin/bash
# Compares byte by byte the output of nxo_fx.cpp at <rev-base> against that of the current tree.
# Usage: check.sh <rev-base>. Exits 0 if all cases match.
set -e
[ -n "$1" ] || { echo "usage: check.sh <rev-base>"; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
root=$(git -C "$here" rev-parse --show-toplevel)
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT

# The header also comes from <rev-base>: so the old API builds against its own .cpp.
mkdir "$tmp/base" "$tmp/new"
for f in nxo_fx.cpp nxo_fx.h; do git -C "$root" show "$1:firmware/src/$f" > "$tmp/base/$f"; done
cp "$root/firmware/src/nxo_fx.cpp" "$root/firmware/src/nxo_fx.h" "$tmp/new/"
for v in base new; do
  c++ -std=c++17 -O2 -DNXO_FX_HOST -I"$tmp/$v" "$here/host.cpp" "$tmp/$v/nxo_fx.cpp" -o "$tmp/host_$v"
done

python3 "$here/make_samples.py" "$tmp/m"

total=0; matching=0
run_case() { # sample sort gf vertical flags
  local m=$1 w h
  w=$(basename "$m" .rgb); w=${w#*_}; h=${w#*x}; w=${w%x*}
  total=$((total + 1))
  "$tmp/host_base"  "$m" "$w" "$h" "$tmp/a.rgb" "$2" "$3" "$4" 1 "$5"
  "$tmp/host_new" "$m" "$w" "$h" "$tmp/b.rgb" "$2" "$3" "$4" 1 "$5"
  if cmp -s "$tmp/a.rgb" "$tmp/b.rgb"; then matching=$((matching + 1))
  else echo "DIFFERENT: $(basename "$m") sort=$2 gf=$3 vertical=$4 flags=$5"; exit 1; fi
}
for m in "$tmp"/m/*.rgb; do
  for sort in 0 1 2 3; do
    for gf in 0.05 0.6 0.92; do
      run_case "$m" $sort $gf $([ "$sort" = 2 ] && echo 1 || echo 0) cs
    done
  done
  for fl in cs cse n i csei; do run_case "$m" 1 0.6 0 $fl; done
done
echo "SAME $matching/$total"
