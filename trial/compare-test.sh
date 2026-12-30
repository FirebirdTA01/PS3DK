#!/usr/bin/env bash
# TRIAL BRANCH ONLY: compare-target-files.py on made trees.  Exit 0 pass.
set -u; c="$(cd "$(dirname "$0")" && pwd)/compare-target-files.py"; w=$(mktemp -d); trap 'rm -rf "$w"' EXIT; cd "$w" || exit 1; st=0
mk() { mkdir -p "$1/lib" "$1/inc" "$1/bin"; echo "int a_very_long_member_name;" > x.c; gcc -c x.c -o h.o; echo one > a_very_long_member_name_1.o; echo "$2" > two.o; rm -f "$1/lib/l.a"; ar rcD "$1/lib/l.a" a_very_long_member_name_1.o two.o; echo "$3" > "$1/inc/h.h"; cp h.o "$1/bin/tool"; echo "$4" >> "$1/bin/tool"; ln -sfn "$5" "$1/lib/link"; }
is() { out="$(python3 -I "$c" "$2" "$3" "$w/list" 2>&1)"; rc=$?; if [ $rc = "$4" ] && grep -qF -- "$5" <<< "$out"; then echo "ok   $1"; else echo "FAIL $1: $rc"; echo "$out"; st=1; fi; }
mk A two h host1 l.a; mk B two h host2 l.a; is "equal target files, the host program differs" A B 0 "3 and 3 target files, 1 archives, 1 host files left out, 0 different"
mk C TWO h host1 l.a; is "a member differs" A C 1 "    two.o: 4 and 4 bytes"
mk D two H host1 l.a; is "a header differs" A D 1 "DIFFERS inc/h.h"
mk E two h host1 other; is "a link differs" A E 1 "DIFFERS lib/link"
mk F two h host1 l.a; echo > F/inc/more.h; is "one file more" A F 1 "ONLY IN B inc/more.h"
mkdir G; is "an empty tree is an error" A G 2 "no target files"; is "no folder is an error" A nowhere 2 "no folder"
exit $st
