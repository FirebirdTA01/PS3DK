#!/bin/bash
# Control for the four-class sweep: drive the REAL sweep.sh against fake
# compilers and check both the counts and the exit status.  Five scenarios:
#   healthy        -> exit 0
#   new crash      -> exit 1
#   known crash only (compiled with its option, still ICEs) -> exit 0
#   known crash gone (compiled with its option, no longer ICEs) -> KNOWN-GONE reported
#   timeout        -> exit 1
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
SWEEP="$HERE/sweep.sh"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
PASS=0; FAIL=0

# Build a fake compiler tree under a fake build root.  The fake "xgcc" is a
# shell script that classifies by the source file's name.  Behaviours:
#   healthy      every compile accepted
#   new-crash    every compile ICEs
#   known-crash  gimplefe-41.c ICEs only with -fgimple, else a __GIMPLE error
#   known-gone   gimplefe-41.c gives a __GIMPLE error without -fgimple but is
#                accepted with it (the crash is gone)
#   hang         sleeps (timeout)
mkroot() {
  local root="$1" behaviour="$2"
  mkdir -p "$root/ppu-gcc16/gcc-16.1.0-build/gcc"
  cat > "$root/ppu-gcc16/gcc-16.1.0-build/gcc/xgcc" <<EOF
#!/bin/bash
# fake xgcc: behaviour=$behaviour
args="\$@"
case " \$args " in *" -fgimple "*) has_fgimple=1;; *) has_fgimple=0;; esac
src="\${args##* }"
name=\$(basename "\$src")
case "$behaviour" in
  healthy) exit 0 ;;
  new-crash) echo "internal compiler error: fake" >&2; exit 1 ;;
  known-crash)
    case "\$name" in *gimplefe-41.c)
      if [ "\$has_fgimple" = 1 ]; then echo "internal compiler error: fake" >&2; exit 1;
      else echo "error: __GIMPLE only valid with -fgimple" >&2; exit 1; fi ;;
    esac
    exit 0 ;;
  known-gone)
    case "\$name" in *gimplefe-41.c)
      if [ "\$has_fgimple" = 0 ]; then echo "error: __GIMPLE only valid with -fgimple" >&2; exit 1; fi ;;
    esac
    exit 0 ;;
  hang) sleep 30 ;;
esac
EOF
  chmod +x "$root/ppu-gcc16/gcc-16.1.0-build/gcc/xgcc"
}

# A testsuite with two files: one named gimplefe-41.c (the known crash) and one
# other.c (a plain file).
mktestsuite() {
  local ts="$1"
  mkdir -p "$ts/gcc.dg/vect"
  echo 'int main(void){return 0;}' > "$ts/gcc.dg/vect/gimplefe-41.c"
  echo 'int main(void){return 0;}' > "$ts/gcc.dg/vect/other.c"
}

check() {
  local name="$1" want_rc="$2" rc="$3" summary="$4" grep_pat="$5"
  local ok=1
  [ "$rc" = "$want_rc" ] || ok=0
  if [ -n "$grep_pat" ]; then grep -q "$grep_pat" "$summary" 2>/dev/null || ok=0; fi
  if [ $ok = 1 ]; then
    PASS=$((PASS+1)); printf 'PASS %-12s rc=%s\n' "$name" "$rc"
  else
    FAIL=$((FAIL+1)); printf 'FAIL %-12s rc=%s want=%s pat=%s\n' "$name" "$rc" "$want_rc" "$grep_pat"
    cat "$summary" 2>/dev/null
  fi
}

# Run sweep.sh once with the given behaviour and extra options; record rc.
run1() {
  local name="$1" behaviour="$2" extra="$3"
  local root="$WORK/$name"
  mkroot "$root" "$behaviour"
  mktestsuite "$root/ts"
  set +e
  bash "$SWEEP" --build-root "$root" --testsuite "$root/ts" --out "$root/out" --timeout 60 $extra > "$root/stdout" 2>&1
  local rc=$?
  set -e
  echo "$rc" > "$root/rc"
}

# 1. healthy: every compile accepted.
run1 healthy healthy ""
check healthy 0 "$(cat $WORK/healthy/rc)" "$WORK/healthy/out/SUMMARY.txt" "KNOWN-CRASHES OK"
# 2. new crash: an unlisted file ICEs -> exit 1.
run1 new-crash new-crash ""
check new-crash 1 "$(cat $WORK/new-crash/rc)" "$WORK/new-crash/out/SUMMARY.txt" "KNOWN-CRASHES FAIL"
# 3. known crash only: pass 1 leaves gimplefe-41.c unaccepted (a __GIMPLE error,
#    not an ICE); pass 2 derives -fgimple for it, the fake ICEs, the entry is
#    judged still-ice, and the run is green -> exit 0.
run1 kc-p1 known-crash ""
run1 kc-p2 known-crash "--pass2 --from-first $WORK/kc-p1/out"
check known-crash 0 "$(cat $WORK/kc-p2/rc)" "$WORK/kc-p2/out/SUMMARY.txt" "still-ice=1"
# 4. known crash gone: pass 1 leaves gimplefe-41.c unaccepted; pass 2 derives
#    -fgimple, the fake accepts with it, so the entry is reported gone.
run1 kg-p1 known-gone ""
run1 kg-p2 known-gone "--pass2 --from-first $WORK/kg-p1/out"
check known-gone 0 "$(cat $WORK/kg-p2/rc)" "$WORK/kg-p2/out/SUMMARY.txt" "gone=1"
# 5. timeout: the fake hangs -> exit 1.  A short timeout so the hang is caught.
run1 timeout hang "--timeout 2"
check timeout 1 "$(cat $WORK/timeout/rc)" "$WORK/timeout/out/SUMMARY.txt" "KNOWN-CRASHES FAIL"

echo "control: $PASS pass, $FAIL fail"
[ $FAIL = 0 ]
