#!/usr/bin/env bash
# Run this from a normal checkout, not a worktree under build/: the
# --check-root case rejects an in-repo destination outside
# build/shader-corpus, and a worktree whose own path contains build/
# makes that guard mis-fire on a path that only looks in-tree.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
script="$repo_root/scripts/fetch-shader-corpus.sh"

fail() {
    printf 'FAIL: %s\n' "$*" >&2
    exit 1
}

csv="$("$script" --list)"

header="$(printf '%s\n' "$csv" | sed -n '1p')"
[[ "$header" == "id,name,repo,ref,path,license,usage,tracked_files,distinct_blobs,cg,vcg,fcg,notes" ]] \
    || fail "unexpected CSV header: $header"

row_for() {
    local id="$1"
    printf '%s\n' "$csv" | awk -F, -v id="$id" '$1 == id { print }'
}

assert_row() {
    local id="$1" usage="$2" tracked="$3" distinct="$4" cg="$5" vcg="$6" fcg="$7"
    local row
    row="$(row_for "$id")"
    [[ -n "$row" ]] || fail "missing row for $id"

    IFS=, read -r rid _name _repo _ref _path _license rusage rtracked rdistinct rcg rvcg rfcg _notes <<<"$row"
    [[ "$rid" == "$id" ]] || fail "$id row id mismatch"
    [[ "$rusage" == "$usage" ]] || fail "$id usage: got $rusage want $usage"
    [[ "$rtracked" == "$tracked" ]] || fail "$id tracked count: got $rtracked want $tracked"
    [[ "$rdistinct" == "$distinct" ]] || fail "$id distinct count: got $rdistinct want $distinct"
    [[ "$rcg" == "$cg" ]] || fail "$id .cg count: got $rcg want $cg"
    [[ "$rvcg" == "$vcg" ]] || fail "$id .vcg count: got $rvcg want $vcg"
    [[ "$rfcg" == "$fcg" ]] || fail "$id .fcg count: got $rfcg want $fcg"
}

assert_row ps3-open-graphics-toolkit fetch-run-only 87 87 0 1 86
assert_row ioquake3-ps3 fetch-run-only 8 8 0 1 7
assert_row th06-ps3 fetch-run-only 11 11 0 1 10
assert_row classicube fetch-run-only 5 5 0 3 2
assert_row crystalct-psl1ght vendor-eligible 14 6 0 7 7
assert_row rsxgl vendor-eligible 10 10 0 5 5
assert_row libretro-common-shaders fetch-run-only 577 572 577 0 0
assert_row ogre-cg-samples fetch-run-only 41 41 41 0 0
assert_row ogre-examples excluded 4 3 4 0 0
assert_row shader-tut excluded 0 0 0 0 0

printf '%s\n' "$csv" | grep -qi 'sce-' && fail "public corpus metadata names private tool prefixes"

# The licence guard is an allowlist: a vendor-eligible source must carry a
# vendorable licence, so flipping a GPL source to vendor-eligible must be
# refused - a denylist would have passed a licence string it did not know.
guard_tmp="$(mktemp -d)"
trap 'rm -rf "$guard_tmp"' EXIT
sed 's/USAGE\[th06-ps3\]="fetch-run-only"/USAGE[th06-ps3]="vendor-eligible"/' "$script" > "$guard_tmp/gpl.sh"
if bash "$guard_tmp/gpl.sh" --dry-run >"$guard_tmp/gpl.out" 2>&1; then
    fail "a GPL source flipped to vendor-eligible was accepted - the licence guard is not an allowlist"
fi
grep -q 'not on the vendorable allowlist' "$guard_tmp/gpl.out" \
    || fail "the GPL-vendor refusal did not name the allowlist"

# A prefix glob would have admitted an ambiguous existing pin: classicube's
# licence string ends in NOASSERTION, so flipping it to vendor-eligible must
# be refused by an exact-match allowlist even though it starts with a BSD
# family name.
sed 's/USAGE\[classicube\]="fetch-run-only"/USAGE[classicube]="vendor-eligible"/' "$script" > "$guard_tmp/cc.sh"
if bash "$guard_tmp/cc.sh" --dry-run >"$guard_tmp/cc.out" 2>&1; then
    fail "an ambiguous BSD-*-NOASSERTION licence was admitted by a prefix match - the allowlist is not exact"
fi
grep -q 'not on the vendorable allowlist' "$guard_tmp/cc.out" \
    || fail "the ambiguous-licence refusal did not name the allowlist"

# An entirely unreviewed licence string is refused, not admitted by shape.
sed 's/LICENSE\[rsxgl\]="BSD-2-Clause-style"/LICENSE[rsxgl]="BSD-2-Clause-style-with-extra-unreviewed-terms"/' "$script" > "$guard_tmp/uk.sh"
if bash "$guard_tmp/uk.sh" --dry-run >"$guard_tmp/uk.out" 2>&1; then
    fail "an unreviewed licence suffix on a vendor-eligible source was accepted"
fi
grep -q 'not on the vendorable allowlist' "$guard_tmp/uk.out" \
    || fail "the unreviewed-licence refusal did not name the allowlist"

# An excluded source named explicitly is refused, not silently fetched.
if bash "$script" --source ogre-examples --root "$guard_tmp/x" >"$guard_tmp/exc.out" 2>&1; then
    fail "an excluded source was fetchable by explicit --source"
fi
grep -q 'is excluded' "$guard_tmp/exc.out" \
    || fail "the excluded --source refusal did not say the source is excluded"

# The exclusion must also fire under --dry-run: the question "what would
# this do?" must not report success for a source the script will not fetch.
if bash "$script" --dry-run --source ogre-examples >"$guard_tmp/dryexc.out" 2>&1; then
    fail "an excluded source reported ok under --dry-run --source"
fi
grep -q 'is excluded' "$guard_tmp/dryexc.out" \
    || fail "the excluded --dry-run refusal did not say the source is excluded"

"$script" --dry-run >/tmp/fetch-shader-corpus-dry-run.out
grep -q '^metadata ok: 10 sources, 757 tracked files, 743 distinct shader blobs$' \
    /tmp/fetch-shader-corpus-dry-run.out \
    || fail "unexpected dry-run summary"

bad_root="$repo_root/docs/build/shader-corpus"
if "$script" --check-root "$bad_root" >/tmp/fetch-shader-corpus-bad-root.out 2>&1; then
    fail "accepted in-repo root outside build/: $bad_root"
fi
grep -q 'destination is not gitignored - refusing to fetch licensed sources into a trackable path' \
    /tmp/fetch-shader-corpus-bad-root.out \
    || fail "bad-root failure did not explain gitignored licensing requirement"
[[ ! -e "$bad_root" ]] || fail "bad-root guard created rejected destination: $bad_root"

"$script" --check-root "$repo_root/build/shader-corpus" >/tmp/fetch-shader-corpus-good-root.out
grep -q 'destination ok:' /tmp/fetch-shader-corpus-good-root.out \
    || fail "ignored in-repo root was not accepted"

"$script" --check-root /tmp/ps3dk-shader-corpus-root-check >/tmp/fetch-shader-corpus-outside-root.out
grep -q 'destination ok:' /tmp/fetch-shader-corpus-outside-root.out \
    || fail "outside-repo root was not accepted"

# --- fail-closed discovery: a git failure that is NOT "no repository" must die,
# --- never fall through to accepting the destination.  Nothing may be created
# --- before that point (mkdir comes after the guard).
gitfail_tmp="$(mktemp -d)"
trap 'rm -rf "$guard_tmp" "$gitfail_tmp"' EXIT

# (a) PATH without git: the discovery cannot run, so it must refuse, not accept.
no_git_root="$gitfail_tmp/no-git-dest"
no_git_bin="$gitfail_tmp/nogit-bin"
mkdir -p "$no_git_bin"
ln -sf "$(command -v bash)" "$no_git_bin/bash"
for tool in dirname basename mkdir find rm cp cat wc tr mv sed awk grep sort uniq head tail; do
    ln -sf "$(command -v "$tool")" "$no_git_bin/$tool" 2>/dev/null || true
done
if PATH="$no_git_bin" "$script" --check-root "$no_git_root" \
        >"$gitfail_tmp/no-git.out" 2>&1; then
    fail "accepted a destination with git unavailable on PATH - discovery is not fail-closed"
fi
grep -q 'cannot establish repository for destination' "$gitfail_tmp/no-git.out" \
    || fail "the git-unavailable refusal did not name the destination"
[[ ! -e "$no_git_root" ]] || fail "the git-unavailable guard created the destination: $no_git_root"

# (b) A folder whose .git file points at a missing gitdir: git fails with an
# --- error that is NOT "no repository at all", and a .git exists above the
# --- destination, so the guard must refuse, not accept.  The destination must
# --- live INSIDE the folder that holds the broken .git, so that the .git is an
# --- ancestor of the destination (nearest_existing_parent walks up from it).
broken_git_root="$gitfail_tmp/broken-parent/dest"
broken_parent="$gitfail_tmp/broken-parent"
mkdir -p "$broken_parent"
printf 'gitdir: %s\n' "$gitfail_tmp/missing-gitdir" > "$broken_parent/.git"
if "$script" --check-root "$broken_git_root" >"$gitfail_tmp/broken-git.out" 2>&1; then
    fail "accepted a destination whose .git points at a missing gitdir - discovery is not fail-closed"
fi
grep -q 'cannot establish repository for destination' "$gitfail_tmp/broken-git.out" \
    || fail "the broken-gitdir refusal did not name the destination"
[[ ! -e "$broken_git_root" ]] || fail "the broken-gitdir guard created the destination: $broken_git_root"

# (c) A plain folder outside every repository is still accepted (the guard must
# --- not turn the existing accept-case into a refusal).
plain_root="$gitfail_tmp/plain-dest"
"$script" --check-root "$plain_root" >"$gitfail_tmp/plain.out" 2>&1 \
    || fail "a plain folder outside every repository was refused: $(cat "$gitfail_tmp/plain.out")"
grep -q 'destination ok:' "$gitfail_tmp/plain.out" \
    || fail "the plain-folder accept case did not report ok"
[[ -d "$plain_root" ]] || fail "the plain-folder accept case did not create the destination"

# --- the ordinary "not a git repository" message is accepted ONLY when it is
# --- exactly that one line and the exit status is 128.  Any other text, an
# --- extra line, or a different exit status is refused.
ordinary_msg='fatal: not a git repository (or any of the parent directories): .git'

# (d) GIT_DIR pointing at a missing folder: git says "not a git repository:
# --- '<path>'", a different message, so the guard must refuse.
gitdir_root="$gitfail_tmp/gitdir-dest"
if GIT_DIR="$gitfail_tmp/missing-gitdir" "$script" --check-root "$gitdir_root" \
        >"$gitfail_tmp/gitdir.out" 2>&1; then
    fail "accepted a destination with GIT_DIR at a missing folder - discovery is not fail-closed"
fi
grep -q 'cannot establish repository for destination' "$gitfail_tmp/gitdir.out" \
    || fail "the GIT_DIR refusal did not name the destination"
[[ ! -e "$gitdir_root" ]] || fail "the GIT_DIR guard created the destination: $gitdir_root"

# --- a fake git in the PATH lets each message/exit-status combination be tested
# --- directly.  Each fake git prints one line (or two) and exits with a chosen
# --- status; the guard must accept ONLY the ordinary single line at 128.
fake_git() {
    local name="$1" body="$2" status="$3"
    local bin="$gitfail_tmp/fake-$name"
    mkdir -p "$bin"
    ln -sf "$(command -v bash)" "$bin/bash"
    local tool
    for tool in dirname basename mkdir find rm cp cat wc tr mv sed awk grep sort uniq head tail; do
        ln -sf "$(command -v "$tool")" "$bin/$tool" 2>/dev/null || true
    done
    printf '#!/bin/sh\n%s\nexit %s\n' "$body" "$status" > "$bin/git"
    chmod +x "$bin/git"
    printf '%s' "$bin"
}

# (e) a fake git that prints the ordinary message but exits 42: refused.
bin42="$(fake_git exit42 "echo '$ordinary_msg' >&2" 42)"
if PATH="$bin42" "$script" --check-root "$gitfail_tmp/dest42" >"$gitfail_tmp/exit42.out" 2>&1; then
    fail "accepted a destination whose fake git printed the ordinary message at exit 42"
fi
grep -q 'cannot establish repository for destination' "$gitfail_tmp/exit42.out" \
    || fail "the exit-42 fake-git refusal did not name the destination"
[[ ! -e "$gitfail_tmp/dest42" ]] || fail "the exit-42 guard created the destination"

# (f) a fake git that prints the ordinary message AND an extra line at 128:
# --- refused (the message is not exactly the one ordinary line).
binextra="$(fake_git extra-line "echo '$ordinary_msg' >&2; echo 'extra line' >&2" 128)"
if PATH="$binextra" "$script" --check-root "$gitfail_tmp/destextra" >"$gitfail_tmp/extra.out" 2>&1; then
    fail "accepted a destination whose fake git printed the ordinary message plus an extra line"
fi
grep -q 'cannot establish repository for destination' "$gitfail_tmp/extra.out" \
    || fail "the extra-line fake-git refusal did not name the destination"
[[ ! -e "$gitfail_tmp/destextra" ]] || fail "the extra-line guard created the destination"

# (g) a fake git that prints the mount-point form at 128: refused (with
# --- GIT_DISCOVERY_ACROSS_FILESYSTEM=1 the ordinary single line is what a real
# --- cross-mount run produces, so the mount-point form is not accepted).
binmount="$(fake_git mount-form "echo 'fatal: not a git repository (or any parent up to mount point /mnt)' >&2; echo 'Stopping at filesystem boundary (GIT_DISCOVERY_ACROSS_FILESYSTEM not set).' >&2" 128)"
if PATH="$binmount" "$script" --check-root "$gitfail_tmp/destmount" >"$gitfail_tmp/mount.out" 2>&1; then
    fail "accepted a destination whose fake git printed the mount-point form"
fi
grep -q 'cannot establish repository for destination' "$gitfail_tmp/mount.out" \
    || fail "the mount-point fake-git refusal did not name the destination"
[[ ! -e "$gitfail_tmp/destmount" ]] || fail "the mount-point guard created the destination"

# (h) a real run with a destination on another mount (/dev/shm) is accepted:
# --- GIT_DISCOVERY_ACROSS_FILESYSTEM=1 makes git search across mount points,
# --- so the ordinary single line is produced and the destination is accepted.
if [[ -d /dev/shm && -w /dev/shm ]]; then
    shm_root="$(mktemp -d /dev/shm/ps3dk-corpus-shm-XXXXXX)"
    if "$script" --check-root "$shm_root/dest" >"$gitfail_tmp/shm.out" 2>&1; then
        grep -q 'destination ok:' "$gitfail_tmp/shm.out" \
            || fail "the /dev/shm accept case did not report ok"
        [[ -d "$shm_root/dest" ]] || fail "the /dev/shm accept case did not create the destination"
    else
        fail "a destination on /dev/shm (another mount) was refused: $(cat "$gitfail_tmp/shm.out")"
    fi
    rm -rf "$shm_root"
fi

# (i) A dangling .git symlink in a folder above the destination: -e is false
# --- for it, so the guard must use -L to see it.  The folder holds a .git that
# --- points at nothing; git fails on it; the guard must refuse, nothing created.
dangle_parent="$gitfail_tmp/dangle-parent"
mkdir -p "$dangle_parent"
ln -s "$gitfail_tmp/missing-target" "$dangle_parent/.git"
dangle_root="$dangle_parent/dest"
if "$script" --check-root "$dangle_root" >"$gitfail_tmp/dangle.out" 2>&1; then
    fail "accepted a destination whose parent holds a dangling .git symlink - _any_git_dir_above does not see it"
fi
grep -q 'cannot establish repository for destination' "$gitfail_tmp/dangle.out" \
    || fail "the dangling-symlink refusal did not name the destination"
[[ ! -e "$dangle_root" ]] || fail "the dangling-symlink guard created the destination: $dangle_root"

# (j) A fake git that prints the ordinary line PLUS an empty line, exit 128:
# --- $(...) strips trailing newlines, so without a marker capture the empty
# --- line would vanish and the destination would be accepted.  The marker keeps
# --- it, so the guard must refuse.
binempty="$(fake_git empty-line "echo '$ordinary_msg' >&2; echo '' >&2" 128)"
if PATH="$binempty" "$script" --check-root "$gitfail_tmp/destempty" >"$gitfail_tmp/empty.out" 2>&1; then
    fail "accepted a destination whose fake git printed the ordinary line plus an empty line - the capture strips the newline"
fi
grep -q 'cannot establish repository for destination' "$gitfail_tmp/empty.out" \
    || fail "the empty-line fake-git refusal did not name the destination"
[[ ! -e "$gitfail_tmp/destempty" ]] || fail "the empty-line guard created the destination"

printf 'fetch-shader-corpus-test: ok\n'
