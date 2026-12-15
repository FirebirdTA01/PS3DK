#!/bin/bash
# Sweep the PPU compiler over the GCC testsuite's C sources and classify every
# compile into exactly one of four classes: accepted (rc=0), compile-error
# (rc!=0, no ICE), ICE (internal compiler error), timeout (rc=124).  The four
# counts must sum to files*8.
#
# Exit status: 0 when the run is green (sum check OK, no new crash, no timeout,
# no gone known crash, at least one file); 1 on any failure (new crash,
# timeout, sum-check fail, zero files, missing known-crashes list).  A gone
# known crash is reported but does not fail the run.
#
# Usage: sweep.sh [options]
#   --build-root DIR   toolchain build root holding ppu-gcc16 (default: $PS3_BUILD_ROOT)
#   --testsuite DIR    gcc source tree's testsuite dir (default: auto-found)
#   --out DIR          where results.tsv / files.txt / SUMMARY.txt go
#   --timeout SECS     per-compile timeout (default 60)
#   --pass2             second pass: add the options the first pass lacks
#                      (installed newlib headers, -std=gnu89 for implicit-int
#                      files, -fgimple for __GIMPLE files)
#   --newlib-include DIR  pass 2: the installed newlib headers (default:
#                      $BUILD_ROOT/ppu-gcc16/../../stage/.../include, see below)
#   --from-first DIR    pass 2: derive the never-accepted file list and the
#                      per-file options from a first pass's results.tsv
set -u
BUILD_ROOT="${PS3_BUILD_ROOT:-$HOME/ps3tc/build}"
TESTSUITE=""
OUT="./ice-sweep-out"
PASS2=0
TIMEOUT=60
NEWLIB_INC=""
FROM_FIRST=""
while [ $# -gt 0 ]; do
  case "$1" in
    --build-root) BUILD_ROOT="$2"; shift 2 ;;
    --testsuite)  TESTSUITE="$2"; shift 2 ;;
    --out)        OUT="$2"; shift 2 ;;
    --timeout)    TIMEOUT="$2"; shift 2 ;;
    --pass2)      PASS2=1; shift ;;
    --newlib-include) NEWLIB_INC="$2"; shift 2 ;;
    --from-first) FROM_FIRST="$2"; shift 2 ;;
    *) echo "unknown option: $1" >&2; exit 2 ;;
  esac
done
GCC_SRC="$BUILD_ROOT/ppu-gcc16/gcc-16.1.0-src"
[ -n "$TESTSUITE" ] || TESTSUITE="$GCC_SRC/gcc/testsuite"
X="$BUILD_ROOT/ppu-gcc16/gcc-16.1.0-build/gcc/xgcc"
B="-B$BUILD_ROOT/ppu-gcc16/gcc-16.1.0-build/gcc/ -isystem $BUILD_ROOT/ppu-gcc16/gcc-16.1.0-build/gcc/include"
if [ "$PASS2" = 1 ]; then
  # Second pass adds the installed newlib headers and the per-file options that
  # the first pass's error classes call for (implicit int -> gnu89, __GIMPLE ->
  # fgimple).  The installed headers live in the stage tree next to the build
  # root; --newlib-include overrides the path.
  if [ -z "$NEWLIB_INC" ]; then
    NEWLIB_INC="$BUILD_ROOT/../stage/ppu/powerpc64-ps3-elf/include"
  fi
  B="$B -isystem $NEWLIB_INC"
fi
[ -x "$X" ] || { echo "xgcc not found at $X; build the toolchain first" >&2; exit 1; }
mkdir -p "$OUT"

# Known crashes: files whose ICE is expected and tracked on a card. An entry is
# judged only when the file was compiled with the option the entry names, so a
# healthy compiler that does not take that option does not report the crash as
# gone.  A missing list is an error.
KNOWN="$(dirname "$0")/known-crashes.txt"
declare -A KNOWN_OPT
if [ ! -f "$KNOWN" ]; then
  echo "known-crashes list not found at $KNOWN" >&2
  exit 1
fi
known_expected=0
while read f opt rest; do
  [ -n "$f" ] || continue
  case "$f" in \#*) continue ;; esac
  known_expected=$((known_expected+1))
  KNOWN_OPT["$f"]="$opt"
done < "$KNOWN"

# Pass 2 file list and per-file options, derived from a first pass.  This reads
# the first pass's results.tsv, so it must happen before this run truncates its
# own results.tsv (which may be the same file when --from-first aliases --out).
declare -A EXTRA
if [ "$PASS2" = 1 ]; then
  [ -n "$FROM_FIRST" ] || { echo "--pass2 needs --from-first DIR (a first pass output)" >&2; exit 2; }
  [ -f "$FROM_FIRST/results.tsv" ] || { echo "first pass results.tsv not found at $FROM_FIRST" >&2; exit 2; }
  # Files with no ACCEPT row in the first pass.
  awk -F'\t' '$1=="ACCEPT"{print $2}' "$FROM_FIRST/results.tsv" | sort -u > "$OUT/accepted-first.txt"
  awk -F'\t' '{print $2}' "$FROM_FIRST/results.tsv" | sort -u > "$OUT/all-first.txt"
  comm -23 "$OUT/all-first.txt" "$OUT/accepted-first.txt" > "$OUT/never-accepted.txt"
  # Per-file option from the file's first error line, chosen by re-running it.
  : > "$OUT/derived-opts.tsv"
  while read f; do
    opt=""
    first=$(timeout "$TIMEOUT" $X $B -O2 -mcpu=cell -maltivec -w -S -o /dev/null "$f" 2>&1 | head -1)
    case "$first" in
      *implicit-int*) opt="-std=gnu89" ;;
      *__GIMPLE*)     opt="-fgimple" ;;
    esac
    printf '%s\t%s\n' "$f" "$opt" >> "$OUT/derived-opts.tsv"
  done < "$OUT/never-accepted.txt"
  SRC="$OUT/never-accepted.txt"
  while IFS=$'\t' read f o; do EXTRA["$f"]="$o"; done < "$OUT/derived-opts.tsv"
else
  ls "$TESTSUITE"/gcc.target/powerpc/*.c "$TESTSUITE"/gcc.dg/torture/*.c \
     "$TESTSUITE"/gcc.c-torture/compile/*.c "$TESTSUITE"/gcc.dg/vect/*.c \
     2>/dev/null > "$OUT/files.txt"
  SRC="$OUT/files.txt"
fi
: > "$OUT/results.tsv"; : > "$OUT/progress.log"

n=0; acc=0; cerr=0; ice=0; tmo=0; known_ice=0; known_gone=0; new_ice=0
while read f; do
  n=$((n+1))
  extra=""
  if [ "$PASS2" = 1 ]; then extra="${EXTRA[$f]:-}"; fi
  file_ice=0
  for O in -O0 -O2 -O3 -Os; do
    for abi in "" "-mlp64"; do
      r=$(timeout "$TIMEOUT" $X $B $extra $abi $O -mcpu=cell -maltivec -w -S -o /dev/null "$f" 2>&1); rc=$?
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
  # Judge a known entry only when the file was compiled with the entry's option.
  is_known=0
  for k in "${!KNOWN_OPT[@]}"; do
    case "$f" in
      *"$k")
        opt="${KNOWN_OPT[$k]}"
        if [ -z "$opt" ] || [ "$extra" = "$opt" ]; then is_known=1; fi
        break ;;
    esac
  done
  if [ $is_known = 1 ]; then
    if [ $file_ice = 1 ]; then known_ice=$((known_ice+1)); else known_gone=$((known_gone+1)); printf 'KNOWN-GONE\t%s\n' "$f" >> "$OUT/results.tsv"; fi
  elif [ $file_ice = 1 ]; then new_ice=$((new_ice+1)); printf 'NEW-ICE\t%s\n' "$f" >> "$OUT/results.tsv"; fi
  if [ $((n % 100)) = 0 ]; then
    echo "$(date +%H:%M:%S) files=$n accepted=$acc compile_error=$cerr ice=$ice timeout=$tmo" >> "$OUT/progress.log"
  fi
done < "$SRC"

tot=$((acc+cerr+ice+tmo))
fail=0
{
  echo "files=$n compiles=$((n*8)) accepted=$acc compile_error=$cerr ice=$ice timeout=$tmo sum=$tot"
  if [ "$tot" = "$((n*8))" ]; then echo "SUM-CHECK OK"; else echo "SUM-CHECK FAIL"; fail=1; fi
  echo "known-crashes: expected=$known_expected still-ice=$known_ice gone=$known_gone new-ice=$new_ice"
  if [ $new_ice -gt 0 ]; then echo "KNOWN-CRASHES FAIL: $new_ice new crash(es)"; fail=1
  elif [ $tmo -gt 0 ]; then echo "KNOWN-CRASHES FAIL: $tmo timeout(s)"; fail=1
  elif [ $n -eq 0 ]; then echo "KNOWN-CRASHES FAIL: zero files swept"; fail=1
  else echo "KNOWN-CRASHES OK"; fi
} > "$OUT/SUMMARY.txt"
cat "$OUT/SUMMARY.txt"
exit $fail
