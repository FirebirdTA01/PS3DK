#!/bin/bash
# Control for the four-class sweep detection: the same detection pipeline must
# flag 8 ICE + 8 TIMEOUT rows for the fakes, and record the accepted and
# compile-error fakes under their own classes.  Runs the detection loop from
# sweep.sh against four fake compilers so the classification itself is checked,
# not just the counters.
set -u
D="$(cd "$(dirname "$0")" && pwd)/control-out"
mkdir -p "$D"; : > "$D/control-results.tsv"
chmod +x "$D"/../ice-fake.sh "$D"/../timeout-fake.sh "$D"/../accept-fake.sh "$D"/../cerror-fake.sh 2>/dev/null || true
for f in ice-fake timeout-fake accept-fake cerror-fake; do
  script="$(dirname "$0")/$f.sh"
  [ -x "$script" ] || { echo "missing fake: $script" >&2; exit 1; }
  for O in -O0 -O2 -O3 -Os; do
    for abi in "" "-mlp64"; do
      r=$(timeout 1 "$script" $abi $O -mcpu=cell -maltivec -w -S -o /dev/null /dev/null 2>&1); rc=$?
      if [ $rc = 124 ]; then
        printf 'TIMEOUT\t%s\t%s\t%s\n' "$f" "$O" "$abi" >> "$D/control-results.tsv"
      elif echo "$r" | grep -q 'internal compiler error'; then
        printf 'ICE\t%s\t%s\t%s\n' "$f" "$O" "$abi" >> "$D/control-results.tsv"
      elif [ $rc = 0 ]; then
        printf 'ACCEPT\t%s\t%s\t%s\n' "$f" "$O" "$abi" >> "$D/control-results.tsv"
      else
        printf 'CERROR\t%s\t%s\t%s\n' "$f" "$O" "$abi" >> "$D/control-results.tsv"
      fi
    done
  done
done
echo "expected: 8 ICE + 8 TIMEOUT + 8 ACCEPT + 8 CERROR"
echo "got: $(grep -c '^ICE' "$D/control-results.tsv") ICE, $(grep -c '^TIMEOUT' "$D/control-results.tsv") TIMEOUT, $(grep -c '^ACCEPT' "$D/control-results.tsv") ACCEPT, $(grep -c '^CERROR' "$D/control-results.tsv") CERROR"
