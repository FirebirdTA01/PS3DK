#!/bin/bash
# Sweep the PPU compiler over the GCC testsuite's C sources and classify every
# compile into exactly one of four classes: accepted (rc=0), compile-error
# (rc!=0, no ICE), ICE (internal compiler error), timeout (rc=124).  The four
# counts must sum to files*8; the script prints SUM-CHECK OK or FAIL.
#
# Usage: sweep.sh [options]
#   --build-root DIR   toolchain build root holding ppu-gcc16 (default: $PS3_BUILD_ROOT)
#   --testsuite DIR    gcc source tree's testsuite dir (default: auto-found)
#   --out DIR          where results.tsv / files.txt / SUMMARY.txt go
#   --pass2             second pass: add the options the first pass lacks
#                      (newlib headers, -std=gnu89 for implicit-int files,
#                       -fgimple for __GIMPLE files), over a file list from
#                      a first pass that recorded no ACCEPT for them
#   --files FILE        pass 2 only: the never-accepted file list
#   --opts FILE          pass 2 only: TSV of (file, extra-option)
set -u
BUILD_ROOT="${PS3_BUILD_ROOT:-$HOME/ps3tc/build}"
TESTSUITE=""
OUT="./ice-sweep-out"
PASS2=0
FILES=""
OPTS=""
while [ $# -gt 0 ]; do
  case "$1" in
    --build-root) BUILD_ROOT="$2"; shift 2 ;;
    --testsuite)  TESTSUITE="$2"; shift 2 ;;
    --out)        OUT="$2"; shift 2 ;;
    --pass2)      PASS2=1; shift ;;
    --files)      FILES="$2"; shift 2 ;;
    --opts)       OPTS="$2"; shift 2 ;;
    *) echo "unknown option: $1" >&2; exit 2 ;;
  esac
done
GCC_SRC="$BUILD_ROOT/ppu-gcc16/gcc-16.1.0-src"
[ -n "$TESTSUITE" ] || TESTSUITE="$GCC_SRC/gcc/testsuite"
X="$BUILD_ROOT/ppu-gcc16/gcc-16.1.0-build/gcc/xgcc"
B="-B$BUILD_ROOT/ppu-gcc16/gcc-16.1.0-build/gcc/ -isystem $BUILD_ROOT/ppu-gcc16/gcc-16.1.0-build/gcc/include"
if [ "$PASS2" = 1 ]; then
  # Second pass adds the newlib headers and the per-file options that the
  # first pass's error classes call for (implicit int -> gnu89, __GIMPLE ->
  # fgimple).  The per-file option map comes from --opts.
  INC="$BUILD_ROOT/ppu-gcc16/newlib-4.4.0-src/newlib/libc/include"
  B="$B -isystem $INC"
  [ -n "$FILES" ] || { echo "--pass2 needs --files" >&2; exit 2; }
  [ -n "$OPTS" ] || { echo "--pass2 needs --opts" >&2; exit 2; }
fi
[ -x "$X" ] || { echo "xgcc not found at $X; build the toolchain first" >&2; exit 1; }
mkdir -p "$OUT"; : > "$OUT/results.tsv"; : > "$OUT/progress.log"
if [ -n "$FILES" ]; then
  SRC="$FILES"
else
  ls "$TESTSUITE"/gcc.target/powerpc/*.c "$TESTSUITE"/gcc.dg/torture/*.c \
     "$TESTSUITE"/gcc.c-torture/compile/*.c "$TESTSUITE"/gcc.dg/vect/*.c \
     2>/dev/null > "$OUT/files.txt"
  SRC="$OUT/files.txt"
fi
# Pass 2 only: map file -> extra option once.
declare -A EXTRA
if [ "$PASS2" = 1 ]; then
  while IFS=$'\t' read f o; do EXTRA["$f"]="$o"; done < "$OPTS"
fi
# Known crashes: files whose ICE is expected and tracked on a card. A run is
# green when every known crash still ICEs and nothing else does; a NEW crash
# fails it, and an entry is reported when its crash is gone.
KNOWN="$(dirname "$0")/known-crashes.txt"
declare -A KNOWN_ICE
if [ -f "$KNOWN" ]; then
  known_expected=0
  while read f rest; do
    [ -n "$f" ] || continue
    case "$f" in \#*) continue ;; esac
    known_expected=$((known_expected+1))
    KNOWN_ICE["$f"]=1
  done < "$KNOWN"
fi
n=0; acc=0; cerr=0; ice=0; tmo=0; known_ice=0; known_gone=0; new_ice=0
while read f; do
  n=$((n+1))
  extra=""
  if [ "$PASS2" = 1 ]; then extra="${EXTRA[$f]:-}"; fi
  file_ice=0
  for O in -O0 -O2 -O3 -Os; do
    for abi in "" "-mlp64"; do
      r=$(timeout 60 $X $B $extra $abi $O -mcpu=cell -maltivec -w -S -o /dev/null "$f" 2>&1); rc=$?
      if [ $rc = 124 ]; then
        tmo=$((tmo+1)); printf 'TIMEOUT\t%s\t%s\t%s\n' "$f" "$O" "$abi" >> "$OUT/results.tsv"
      elif echo "$r" | grep -q 'internal compiler error'; then
        ice=$((ice+1)); file_ice=1; printf 'ICE\t%s\t%s\t%s\n' "$f" "$O" "$abi" >> "$OUT/results.tsv"
      elif [ $rc = 0 ]; then
        acc=$((acc+1)); printf 'ACCEPT\t%s\t%s\t%s\n' "$f" "$O" "$abi" >> "$OUT/results.tsv"
      else
        cerr=$((cerr+1)); printf 'CERROR\t%s\t%s\t%s\n' "$f" "$O" "$abi" >> "$OUT/results.tsv"
      fi
    done
  done
  # A known entry matches when the file's path ends in the entry's suffix.
  is_known=0
  if [ -n "${KNOWN_ICE[$f]:-}" ]; then is_known=1; else
    for k in "${!KNOWN_ICE[@]}"; do case "$f" in *"$k") is_known=1; break ;; esac; done
  fi
  if [ $is_known = 1 ]; then
    if [ $file_ice = 1 ]; then known_ice=$((known_ice+1)); else known_gone=$((known_gone+1)); printf 'KNOWN-GONE\t%s\n' "$f" >> "$OUT/results.tsv"; fi
  elif [ $file_ice = 1 ]; then new_ice=$((new_ice+1)); printf 'NEW-ICE\t%s\n' "$f" >> "$OUT/results.tsv"; fi
  if [ $((n % 100)) = 0 ]; then
    echo "$(date +%H:%M:%S) files=$n accepted=$acc compile_error=$cerr ice=$ice timeout=$tmo" >> "$OUT/progress.log"
  fi
done < "$SRC"
tot=$((acc+cerr+ice+tmo))
echo "files=$n compiles=$((n*8)) accepted=$acc compile_error=$cerr ice=$ice timeout=$tmo sum=$tot" | tee "$OUT/SUMMARY.txt"
[ "$tot" = "$((n*8))" ] && echo "SUM-CHECK OK" >> "$OUT/SUMMARY.txt" || echo "SUM-CHECK FAIL" >> "$OUT/SUMMARY.txt"
if [ -f "$KNOWN" ]; then
  echo "known-crashes: expected=$known_expected still-ice=$known_ice gone=$known_gone new-ice=$new_ice" | tee -a "$OUT/SUMMARY.txt"
  if [ $new_ice = 0 ] && [ $known_gone = 0 ]; then echo "KNOWN-CRASHES OK" | tee -a "$OUT/SUMMARY.txt"; else echo "KNOWN-CRASHES FAIL" | tee -a "$OUT/SUMMARY.txt"; fi
fi
