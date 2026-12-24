#!/usr/bin/env bash
# The SDK headers' PSL1GHT behaviour under __PS3DK_PSL1GHT__ (defined by
# -mpsl1ght, gcc-16.x 0094), as PSL1GHT's own toolchain had it:
#   - <sys/types.h> declares no pthread types (newlib 0022), so code with its
#     own pthread shim compiles; <pthread.h> still brings them, even after
#     <sys/types.h>, and <signal.h>'s pthread_kill comes with them;
# Without the macro, the platform behaviour stands: the shim's typedefs clash
# with the pthread types.
# <sys/stat.h> keeps st_atime / st_mtime / st_ctime in both modes
# (stat-time-macros-test.sh covers the opt-out).
# PSL1GHT's names for the memory and socket system calls are there in both modes.
# The macro is passed explicitly, so any PPU compiler serves.
#
# usage: psl1ght-mode-headers-test.sh [--ps3dev DIR] [-- -I<dir>...]
#   Extra arguments go first on each compile (e.g. -I overlays of headers not
#   installed yet).  Skips without PS3DEV, or when the installed headers predate
#   the change (the red control).  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
ps3dev="${PS3DEV:-}"; extra=(); named=0
while [ $# -gt 0 ]; do
    case $1 in
        --ps3dev) ps3dev=$2; named=1; shift 2 ;;
        --) shift; extra=("$@"); named=1; break ;;
        *) echo "usage: $0 [--ps3dev DIR] [-- -I<dir>...]"; exit 2 ;;
    esac
done
[ -n "$ps3dev" ] || { echo "SKIP: psl1ght-mode-headers-test (set PS3DEV)"; exit 0; }
cc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
[ -x "$cc" ] || cc="$cc.exe"
[ -x "$cc" ] || { echo "psl1ght-mode-headers: no compiler under $ps3dev"; exit 2; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT

cat > "$work/shim.c" <<'EOF'
#include <sys/types.h>
#include <signal.h>
typedef unsigned long long pthread_t;      /* a PSL1GHT port's own pthread shim */
typedef int pthread_attr_t;
typedef int pthread_mutex_t;
int main(void) { pthread_t t = 0; (void)t; return 0; }
EOF
cat > "$work/pthread.c" <<'EOF'
#include <sys/types.h>
#include <signal.h>
#include <pthread.h>
#include <signal.h>
static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
static void *run(void *a) { return a; }
int f(void) { pthread_t t; return pthread_create(&t, 0, run, 0) + pthread_mutex_lock(&m) + pthread_kill(t, 0); }
EOF
cat > "$work/stat.c" <<'EOF'
#include <sys/stat.h>
long g(const struct stat *s) { return (long)(s->st_mtime + s->st_atime + s->st_ctime); }
EOF

cat > "$work/names.c" <<'EOF'
#include <sys/memory.h>
#include <sys/socket.h>
s32 (*select_call)(int, fd_set *, fd_set *, fd_set *, struct timeval *) = sysNetSelect;
s32 memory(sys_mem_container_t c, sys_mem_id_t id)
{
    sys_mem_addr_t a = 0, b = 0;
    s32 r = sysMemoryAllocate((size_t)1 << 20, SYS_MEMORY_PAGE_SIZE_1M, &a) | sysMemoryFree(a);
    r |= sysMemAllocateFromContainer((size_t)1 << 20, c, SYS_MEMORY_PAGE_SIZE_1M, &a);
    r |= sysMMapperAllocateAddress((size_t)1 << 28, SYS_MEMORY_PAGE_SIZE_1M | SYS_MEMORY_ACCESS_RIGHT_ANY, (size_t)1 << 28, &a);
    r |= sysMMapperSearchAndMap(a, id, SYS_MEMORY_PROT_READ_WRITE, &b);
    return r | sysMMapperFreeAddress(a);
}
s32 sockets(const struct sockaddr *to, struct sockaddr *from, char *data)
{
    socklen_t n = sizeof *from;
    fd_set set;
    struct timeval t = { 1, 0 };
    int s = sysNetSocket(AF_INET, SOCK_DGRAM, 0);
    FD_ZERO(&set);
    return sysNetBind(s, to, n) | sysNetConnect(s, to, n) | sysNetListen(s, 1) | sysNetAccept(s, from, &n)
         | sysNetGetPeerName(s, from, &n) | sysNetGetSockName(s, from, &n) | sysNetSelect(1, &set, 0, 0, &t)
         | sysNetSendto(s, data, 4, 0, to, n) | sysNetRecvfrom(s, data, 4, 0, from, &n)
         | sysNetShutdown(s, SHUT_RDWR) | sysNetClose(s);
}
EOF
cp "$work/names.c" "$work/names.cpp"

ok() {   # SOURCE MODE(on|off) -> exit status of the compile
    local flags=()
    local std=-std=gnu11
    case $1 in *.cpp) std=-std=gnu++17 ;; esac
    [ "$2" = on ] && flags=(-D__PS3DK_PSL1GHT__)
    "$cc" "${extra[@]}" $std -fsyntax-only "${flags[@]}" "$work/$1" > "$work/log" 2>&1
}
if [ $named -eq 0 ] && ! grep -rqs '_PS3DK_WANT_PTHREAD_TYPES' "$ps3dev/ppu/include/pthread.h"; then
    echo "SKIP: psl1ght-mode-headers-test (installed headers without the PSL1GHT-mode change; they are the red control)"; exit 0
fi
status=0
row() {   # WHAT SOURCE MODE WANT(pass|fail)
    if ok "$2" "$3"; then got=pass; else got=fail; fi
    if [ "$got" = "$4" ]; then echo "psl1ght-mode-headers: ok   $1"
    else echo "psl1ght-mode-headers: FAIL $1 (compile ${got}ed: $(grep -m1 -E 'error' "$work/log" | cut -c1-140))"; status=1; fi
}
row "PSL1GHT mode: a port's own pthread shim compiles"                         shim.c    on  pass
row "platform mode: the shim clashes with the SDK's pthread types"             shim.c    off fail
row "PSL1GHT mode: <pthread.h> after <sys/types.h> brings the types, pthread_kill" pthread.c on pass
row "platform mode: the same pthread code compiles"                            pthread.c off pass
row "PSL1GHT mode: st_mtime / st_atime / st_ctime are members"                 stat.c    on  pass
row "platform mode: st_mtime / st_atime / st_ctime are members"                stat.c    off pass
extra+=(-Wall -Wextra -Werror)
for m in on off; do
    row "memory and socket system calls under their PSL1GHT names (C, mode $m)"   names.c   $m pass
    row "the same in C++ (mode $m)"                                               names.cpp $m pass
done
[ $status -eq 0 ] && echo "psl1ght-mode-headers-test: PASS" || echo "psl1ght-mode-headers-test: FAIL"
exit $status
