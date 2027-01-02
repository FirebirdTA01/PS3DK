/* ps3dk-run: the application's data from the host (ps3dk-run --app-home), the hook's half.
 * See docs/design/ps3dk-run-app-data.md and host/src/appfs.rs.
 *
 * The injection links the application with -Wl,--wrap for the cellFs calls, cellGameContentPermit and librt's
 * file entries (the __librt_*_r functions the C runtime stores in libsysbase's system-call table).  Every
 * wrapper passes straight through unless this is a loader run whose host serves an app home: then paths under
 * /app_home go to the host over a file connection, and cellGameContentPermit reports /app_home as the content
 * and USRDIR paths.  Host files get descriptors 0x7000 + slot: newlib keeps a FILE's descriptor in a short, and
 * lv2 hands out only small descriptors (bit 30 marks librt sockets).  Read-only: opening for writing fails with EROFS.
 *
 * Staged runs (ps3dk-run --app-home <dir> --stage): the loader has placed the data in runs/<run id>/app_home/.  Then
 * no file connection is made: cellGameContentPermit reports that directory itself (so system libraries that open
 * files by path find them too), and /app_home paths are rewritten onto it and passed to the real calls. */
#include "../common/prn_hmac.h"
#include "../common/prn_net.h"
#include "../common/ps3dk_run_proto.h"

#include <cell/fs/cell_fs_file_api.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <reent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>

#ifndef TCP_NODELAY
#define TCP_NODELAY 1   /* the BSD value; the PS3 network stack is BSD-derived */
#endif

/* from ps3dk_run_hook.c: the run's callback address and key, when this is a loader run (0), else -1 */
int ps3dk_run_hook__fs_link(char ip[16], uint16_t *port, uint8_t kr[32], uint32_t *run);

#define APP_HOME   "/app_home"
/* below 32768: newlib keeps a FILE's descriptor in a short; far above lv2's small descriptors */
#define VFD_BASE   0x7000
#define VFD_SLOTS  64
/* Read-ahead per open file: games read in small pieces (Mossbrook: about 7 bytes per call), and over the network
 * each call was a round trip; one request now fills this much, later reads come from memory. */
#define READ_AHEAD (256u * 1024u)
#define IS_VFD(fd) (((fd) & ~(VFD_SLOTS - 1)) == VFD_BASE)

typedef struct {
    int used, dir;
    uint32_t handle;        /* host handle (files) */
    uint64_t size, mtime, pos;
    uint8_t *list;          /* directories: the LIST reply body, entries parsed on readdir */
    uint8_t *cache;         /* files: READ_AHEAD bytes starting at cache_off, cache_len of them valid */
    uint64_t cache_off;
    uint32_t cache_len;
    uint32_t list_len, count, next;
} vfile;

static struct {
    pthread_mutex_t lock;
    int state;              /* 0 not tried, 1 serving, -1 off (not a loader run, no --app-home, or the link broke) */
    int lost;               /* a host was serving and the connection broke */
    int fd;
    uint8_t kr[32];
    uint32_t run, seq, req;
    uint8_t *buf;           /* one reply */
    vfile f[VFD_SLOTS];
} A = { .lock = PTHREAD_MUTEX_INITIALIZER, .fd = -1 };

/* ---- the file connection ---- */
/* One request in ONE write (header, payload, tag): with the frame and its tag in two writes, Nagle's algorithm
 * held the tag until the host's delayed ACK, about 75 ms per request on the console (measured). */
static int send_req(uint8_t type, const uint8_t *p, uint32_t n)
{
    uint8_t f[9 + 1100 + PRN_TAG];
    if (n > 1100) return -1;
    prn_put32(f, PRN_MAGIC);
    f[4] = type;
    prn_put32(f + 5, n);
    memcpy(f + 9, p, n);
    prn_tag(A.kr, PRN_DIR_FS, A.seq, type, p, n, f + 9 + n);
    return prn_send_all(A.fd, f, 9 + n + PRN_TAG);
}

/* The reply to the request just sent: its type must be `want`; returns the payload length, or -1. */
static int recv_reply(uint8_t want)
{
    uint8_t t, tag[PRN_TAG], expect[PRN_TAG];
    uint32_t n;
    if (prn_recv_header(A.fd, &t, &n) != 0 || t != want || n > PRN_MAX_FRAME || n < 8) return -1;
    if (prn_recv_all(A.fd, A.buf, n) != 0 || prn_recv_all(A.fd, tag, sizeof tag) != 0) return -1;
    prn_tag(A.kr, PRN_DIR_FS_HOST, A.seq, t, A.buf, n, expect);
    if (prn_tag_diff(tag, expect)) return -1;
    A.seq++;
    return (int)n;
}

static void link_down(void)
{
    if (A.fd >= 0) socketclose(A.fd);
    A.fd = -1;
    if (A.state > 0) A.lost = 1;
    A.state = -1;
}

static int staged(void);

/* With the lock held: is the host serving an app home?  Connects on first use. */
static int serving(void)
{
    if (A.state) return A.state > 0;
    char ip[16];
    uint16_t port;
    A.state = -1;
    if (staged()) return 0;
    if (ps3dk_run_hook__fs_link(ip, &port, A.kr, &A.run) != 0) return 0;
    if (!A.buf && !(A.buf = malloc(PRN_MAX_FRAME))) return 0;
    if ((A.fd = prn_connect(ip, port, 5)) < 0) return 0;
    {
        int one = 1;
        setsockopt(A.fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);   /* best effort */
    }
    uint8_t p[4], tag[PRN_TAG], expect[PRN_TAG], t;
    uint32_t n;
    prn_put32(p, A.run);
    A.seq = 0;
    if (send_req(PRN_FS_HELLO, p, 4) != 0 || prn_recv_header(A.fd, &t, &n) != 0 || t != PRN_FS_HELLO_OK || n != 4 ||
        prn_recv_all(A.fd, A.buf, 4) != 0 || prn_recv_all(A.fd, tag, sizeof tag) != 0) {
        link_down();   /* no --app-home on the host: it closed the connection */
        return 0;
    }
    prn_tag(A.kr, PRN_DIR_FS_HOST, 0, t, A.buf, 4, expect);
    if (prn_tag_diff(tag, expect) || prn_get32(A.buf) != A.run) { link_down(); return 0; }
    A.seq = 1;
    A.state = 1;
    return 1;
}

/* The path below /app_home, normalized the way the file system resolves it: empty and "." components dropped,
 * ".." removes the previous one ("" is /app_home itself).  NULL when the path is not under /app_home.  A path that
 * climbs above /app_home becomes the invalid marker "..", which the host refuses (a missing file to the caller).
 * Returns a per-thread buffer. */
static const char *app_rel(const char *path)
{
    static __thread char out[1100];
    if (!path || strncmp(path, APP_HOME, sizeof APP_HOME - 1) != 0) return NULL;
    const char *r = path + sizeof APP_HOME - 1;
    if (*r != 0 && *r != '/') return NULL;
    size_t n = 0;
    while (*r) {
        while (*r == '/') r++;
        const char *c = r;
        while (*r && *r != '/') r++;
        size_t len = (size_t)(r - c);
        if (len == 0 || (len == 1 && c[0] == '.')) continue;
        if (len == 2 && c[0] == '.' && c[1] == '.') {
            if (n == 0) return "..";
            while (n > 0 && out[n - 1] != '/') n--;
            if (n > 0) n--;   /* the separator */
            continue;
        }
        if (n + (n ? 1 : 0) + len >= sizeof out) return "..";
        if (n) out[n++] = '/';
        memcpy(out + n, c, len);
        n += len;
    }
    out[n] = 0;
    return out;
}

/* With the lock held: one request carrying a path; returns the reply length or -1 (the link is then down). */
static int path_req(uint8_t type, uint8_t want, const char *rel)
{
    size_t len = strlen(rel);
    while (len && rel[len - 1] == '/') len--;
    if (len > 1024) return -2;
    uint8_t p[4 + 2 + 1024];
    prn_put32(p, ++A.req);
    prn_put16(p + 4, (uint16_t)len);
    memcpy(p + 6, rel, len);
    if (send_req(type, p, (uint32_t)(6 + len)) != 0) { link_down(); return -1; }
    int n = recv_reply(want);
    if (n < 0) link_down();
    return n;
}

static int s32_at(const uint8_t *p) { return (int)prn_get32(p); }

/* host error -> errno */
static int err_errno(int e)
{
    switch (e) {
    case PRN_FSE_NOENT: return ENOENT;
    case PRN_FSE_ISDIR: return EISDIR;
    case PRN_FSE_NOTDIR: return ENOTDIR;
    case PRN_FSE_INVAL: return EINVAL;
    case PRN_FSE_BADF: return EBADF;
    case PRN_FSE_MFILE: return EMFILE;
    default: return EIO;
    }
}

static CellFsErrno err_cellfs(int e)
{
    switch (e) {
    case PRN_FSE_NOENT: return CELL_FS_ENOENT;
    case PRN_FSE_ISDIR: return CELL_FS_EISDIR;
    case PRN_FSE_NOTDIR: return CELL_FS_ENOTDIR;
    case PRN_FSE_INVAL: return CELL_FS_EINVAL;
    case PRN_FSE_BADF: return CELL_FS_EBADF;
    case PRN_FSE_MFILE: return CELL_FS_EMFILE;
    default: return CELL_FS_EIO;
    }
}

static int new_slot(void)
{
    for (int i = 0; i < VFD_SLOTS; i++)
        if (!A.f[i].used) { memset(&A.f[i], 0, sizeof A.f[i]); A.f[i].used = 1; return i; }
    return -1;
}

static vfile *slot_of(int fd) { return IS_VFD(fd) && A.f[fd - VFD_BASE].used ? &A.f[fd - VFD_BASE] : NULL; }

/* With the lock held: open a host file or directory; returns 0 and the slot, or a PRN_FSE_* error. */
static int v_open(const char *rel, int want_dir, int *slot)
{
    int n, s, e;
    if (want_dir) {
        n = path_req(PRN_FS_LIST, PRN_FS_LISTR, rel);
        if (n < 0) return PRN_FSE_IO;
        if ((e = s32_at(A.buf + 4)) != 0) return e;
        if ((s = new_slot()) < 0) return PRN_FSE_MFILE;
        A.f[s].dir = 1;
        A.f[s].count = prn_get32(A.buf + 9);
        A.f[s].list_len = (uint32_t)n - 13;
        if (!(A.f[s].list = malloc(A.f[s].list_len ? A.f[s].list_len : 1))) { A.f[s].used = 0; return PRN_FSE_MFILE; }
        memcpy(A.f[s].list, A.buf + 13, A.f[s].list_len);
    } else {
        n = path_req(PRN_FS_OPEN, PRN_FS_OPENED, rel);
        if (n < 0) return PRN_FSE_IO;
        if ((e = s32_at(A.buf + 4)) < 0) return e;
        if ((s = new_slot()) < 0) return PRN_FSE_MFILE;
        A.f[s].handle = (uint32_t)e;
        A.f[s].size = prn_get64(A.buf + 9);
        A.f[s].mtime = prn_get64(A.buf + 17);
    }
    *slot = s;
    return 0;
}

/* With the lock held: one READ request into dst; returns the bytes, or a PRN_FSE_* error. */
static int64_t v_fetch(vfile *v, uint64_t off, void *dst, uint32_t chunk)
{
    uint8_t p[20];
    prn_put32(p, ++A.req);
    prn_put32(p + 4, v->handle);
    prn_put64(p + 8, off);
    prn_put32(p + 16, chunk);
    if (send_req(PRN_FS_READ, p, sizeof p) != 0) { link_down(); return PRN_FSE_IO; }
    int n = recv_reply(PRN_FS_DATA);
    if (n < 0) { link_down(); return PRN_FSE_IO; }
    int got = s32_at(A.buf + 4);
    if (got < 0) return got;
    if ((uint32_t)got > chunk || 8 + got > n) return PRN_FSE_IO;
    memcpy(dst, A.buf + 8, (size_t)got);
    return got;
}

/* With the lock held: read up to `len` bytes at the file's position; returns the bytes, or a PRN_FSE_* error.
 * Reads smaller than READ_AHEAD go through the file's cache; larger ones straight into the caller's buffer. */
static int64_t v_read(vfile *v, void *dst, uint64_t len)
{
    uint64_t done = 0;
    while (done < len && v->pos < v->size) {
        uint64_t want = len - done;
        if (v->cache && v->pos >= v->cache_off && v->pos < v->cache_off + v->cache_len) {
            uint64_t avail = v->cache_off + v->cache_len - v->pos;
            uint64_t k = want < avail ? want : avail;
            memcpy((uint8_t *)dst + done, v->cache + (v->pos - v->cache_off), (size_t)k);
            done += k;
            v->pos += k;
            continue;
        }
        if (want < READ_AHEAD && (v->cache || (v->cache = malloc(READ_AHEAD)))) {
            int64_t got = v_fetch(v, v->pos, v->cache, READ_AHEAD);
            if (got < 0) { v->cache_len = 0; return done ? (int64_t)done : got; }
            v->cache_off = v->pos;
            v->cache_len = (uint32_t)got;
            if (got == 0) break;
            continue;
        }
        uint32_t chunk = (uint32_t)(want > PRN_FS_MAX_READ ? PRN_FS_MAX_READ : want);
        int64_t got = v_fetch(v, v->pos, (uint8_t *)dst + done, chunk);
        if (got < 0) return done ? (int64_t)done : got;
        if (got == 0) break;
        done += (uint64_t)got;
        v->pos += (uint64_t)got;
    }
    return (int64_t)done;
}

static void v_close(vfile *v)
{
    if (!v->dir && A.state > 0) {
        uint8_t p[8];
        prn_put32(p, ++A.req);
        prn_put32(p + 4, v->handle);
        if (send_req(PRN_FS_CLOSE, p, sizeof p) != 0 || recv_reply(PRN_FS_CLOSED) < 0) link_down();
    }
    free(v->list);
    free(v->cache);
    memset(v, 0, sizeof *v);
}

/* The next directory entry of a host directory: 1 and its type/name, or 0 at the end. */
static int v_next(vfile *v, uint8_t *type, uint64_t *size, char *name, size_t cap)
{
    uint32_t at = 0;
    for (uint32_t i = 0; i < v->count && at + 11 <= v->list_len; i++) {
        uint16_t nl = prn_get16(v->list + at + 9);
        if (at + 11 + nl > v->list_len) return 0;
        if (i == v->next) {
            *type = v->list[at];
            *size = prn_get64(v->list + at + 1);
            size_t k = nl < cap - 1 ? nl : cap - 1;
            memcpy(name, v->list + at + 11, k);
            name[k] = 0;
            v->next++;
            return 1;
        }
        at += 11u + nl;
    }
    return 0;
}

static int64_t v_seek(vfile *v, int64_t off, int whence)
{
    int64_t base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? (int64_t)v->pos : whence == SEEK_END ? (int64_t)v->size : -1;
    if (base < 0 || base + off < 0) return -1;
    v->pos = (uint64_t)(base + off);
    return (int64_t)v->pos;
}

static void fill_stat(struct stat *st, int dir, uint64_t size, uint64_t mtime)
{
    memset(st, 0, sizeof *st);
    st->st_mode = (dir ? S_IFDIR | 0555 : S_IFREG | 0444);
    st->st_size = (off_t)size;
    st->st_mtim.tv_sec = (time_t)mtime;
    st->st_atim.tv_sec = st->st_ctim.tv_sec = (time_t)mtime;
    st->st_blksize = 65536;
    st->st_nlink = 1;
}

static void fill_cellfs_stat(CellFsStat *sb, int dir, uint64_t size, uint64_t mtime)
{
    memset(sb, 0, sizeof *sb);
    sb->st_mode = (CellFsMode)(dir ? CELL_FS_S_IFDIR | 0555 : CELL_FS_S_IFREG | 0444);
    sb->st_size = size;
    sb->st_mtime = sb->st_atime = sb->st_ctime = (time_t)mtime;
    sb->st_blksize = 65536;
}

/* With the lock held: stat a host path; 0 and its type/size/mtime, or a PRN_FSE_* error. */
static int v_stat(const char *rel, int *dir, uint64_t *size, uint64_t *mtime)
{
    int n = path_req(PRN_FS_STAT, PRN_FS_STATR, rel);
    if (n < 0) return PRN_FSE_IO;
    int e = s32_at(A.buf + 4);
    if (e) return e;
    *dir = A.buf[8] == PRN_FS_TYPE_DIR;
    *size = prn_get64(A.buf + 9);
    *mtime = prn_get64(A.buf + 17);
    return 0;
}

#define LOCKED(expr) ({ pthread_mutex_lock(&A.lock); __typeof__(expr) r_ = (expr); pthread_mutex_unlock(&A.lock); r_; })

/* ---- staged runs: the data is on disk in runs/<run id>/app_home ---- */
CellFsErrno __real_cellFsStat(const char *, CellFsStat *);
static int staged_state;            /* 0 not checked, 1 staged, -1 not */
static char staged_root[96];

/* With the lock held: did the loader stage this run's data? */
static int staged(void)
{
    if (staged_state) return staged_state > 0;
    char ip[16];
    uint16_t port;
    uint8_t kr[32];
    uint32_t run;
    CellFsStat sb;
    staged_state = -1;
    if (ps3dk_run_hook__fs_link(ip, &port, kr, &run) != 0) return 0;
    memset(kr, 0, sizeof kr);
    snprintf(staged_root, sizeof staged_root, "%s/%u/app_home", PRN_RUNS_DIR, (unsigned)run);
    if (__real_cellFsStat(staged_root, &sb) == CELL_FS_SUCCEEDED && (sb.st_mode & CELL_FS_S_IFDIR)) staged_state = 1;
    return staged_state > 0;
}

/* The on-disk path for an /app_home path in a staged run (a per-thread buffer), or NULL: not staged, not under
 * /app_home, or climbing out of it (then the path is left alone and fails as /app_home does). */
static const char *staged_path(const char *path)
{
    static __thread char out[1200];
    if (!path || strncmp(path, APP_HOME, sizeof APP_HOME - 1) != 0 || !LOCKED(staged())) return NULL;
    const char *rel = app_rel(path);
    if (!rel || !strcmp(rel, "..")) return NULL;
    if (snprintf(out, sizeof out, "%s%s%s", staged_root, *rel ? "/" : "", rel) >= (int)sizeof out) return NULL;
    return out;
}

/* The path for the host when this /app_home path is the host's, or NULL: then the real call gets the path as it
 * is.  Without the loader, or with one whose host serves no app home, /app_home is the system's (RPCS3 and other
 * loaders provide it).  After a broken connection it stays the host's and its files are missing, so that one run
 * never mixes two sources.  In a staged run staged_path has taken every valid path; one that climbs out of
 * /app_home or is too long is missing. */
static const char *host_rel(const char *path)
{
    const char *rel = app_rel(path);
    return rel && LOCKED(staged() || serving() || A.lost) ? rel : NULL;
}

/* ---- cellGame: the content and USRDIR paths ---- */
int __real_cellGameContentPermit(char *contentInfoPath, char *usrdirPath);
int __wrap_cellGameContentPermit(char *contentInfoPath, char *usrdirPath)
{
    int r = __real_cellGameContentPermit(contentInfoPath, usrdirPath);
    if (r != 0) return r;
    pthread_mutex_lock(&A.lock);
    const char *home = staged() ? staged_root : serving() ? APP_HOME : NULL;
    pthread_mutex_unlock(&A.lock);
    if (home) {
        if (contentInfoPath) strcpy(contentInfoPath, home);
        if (usrdirPath) strcpy(usrdirPath, home);
    }
    return r;
}

/* ---- cellFs ---- */
CellFsErrno __real_cellFsOpen(const char *, int, int *, const void *, uint64_t);
CellFsErrno __wrap_cellFsOpen(const char *path, int flags, int *fd, const void *arg, uint64_t size)
{
    const char *sp = staged_path(path);
    if (sp) return __real_cellFsOpen(sp, flags, fd, arg, size);
    const char *rel = host_rel(path);
    if (!rel) return __real_cellFsOpen(path, flags, fd, arg, size);
    pthread_mutex_lock(&A.lock);
    CellFsErrno r;
    int s;
    if (!serving()) r = CELL_FS_ENOENT;
    else if ((flags & 3) != CELL_FS_O_RDONLY || (flags & (CELL_FS_O_CREAT | CELL_FS_O_TRUNC))) r = CELL_FS_EROFS;
    else {
        int e = v_open(rel, 0, &s);
        r = e ? err_cellfs(e) : CELL_FS_SUCCEEDED;
        if (!e && fd) *fd = VFD_BASE + s;
    }
    pthread_mutex_unlock(&A.lock);
    return r;
}

CellFsErrno __real_cellFsRead(int, void *, uint64_t, uint64_t *);
CellFsErrno __wrap_cellFsRead(int fd, void *buf, uint64_t nbytes, uint64_t *nread)
{
    if (!IS_VFD(fd)) return __real_cellFsRead(fd, buf, nbytes, nread);
    pthread_mutex_lock(&A.lock);
    vfile *v = slot_of(fd);
    CellFsErrno r = CELL_FS_EBADF;
    if (v && !v->dir) {
        int64_t n = v_read(v, buf, nbytes);
        r = n < 0 ? err_cellfs((int)n) : CELL_FS_SUCCEEDED;
        if (nread) *nread = n < 0 ? 0 : (uint64_t)n;
    }
    pthread_mutex_unlock(&A.lock);
    return r;
}

CellFsErrno __real_cellFsClose(int);
CellFsErrno __wrap_cellFsClose(int fd)
{
    if (!IS_VFD(fd)) return __real_cellFsClose(fd);
    pthread_mutex_lock(&A.lock);
    vfile *v = slot_of(fd);
    if (v && !v->dir) v_close(v);
    pthread_mutex_unlock(&A.lock);
    return v ? CELL_FS_SUCCEEDED : CELL_FS_EBADF;
}

CellFsErrno __real_cellFsLseek(int, int64_t, int, uint64_t *);
CellFsErrno __wrap_cellFsLseek(int fd, int64_t offset, int whence, uint64_t *pos)
{
    if (!IS_VFD(fd)) return __real_cellFsLseek(fd, offset, whence, pos);
    pthread_mutex_lock(&A.lock);
    vfile *v = slot_of(fd);
    int64_t p = v && !v->dir ? v_seek(v, offset, whence) : -1;
    pthread_mutex_unlock(&A.lock);
    if (p < 0) return v ? CELL_FS_EINVAL : CELL_FS_EBADF;
    if (pos) *pos = (uint64_t)p;
    return CELL_FS_SUCCEEDED;
}

CellFsErrno __real_cellFsFstat(int, CellFsStat *);
CellFsErrno __wrap_cellFsFstat(int fd, CellFsStat *sb)
{
    if (!IS_VFD(fd)) return __real_cellFsFstat(fd, sb);
    pthread_mutex_lock(&A.lock);
    vfile *v = slot_of(fd);
    if (v && sb) fill_cellfs_stat(sb, v->dir, v->size, v->mtime);
    pthread_mutex_unlock(&A.lock);
    return v ? CELL_FS_SUCCEEDED : CELL_FS_EBADF;
}

CellFsErrno __real_cellFsStat(const char *, CellFsStat *);
CellFsErrno __wrap_cellFsStat(const char *path, CellFsStat *sb)
{
    const char *sp = staged_path(path);
    if (sp) return __real_cellFsStat(sp, sb);
    const char *rel = host_rel(path);
    if (!rel) return __real_cellFsStat(path, sb);
    pthread_mutex_lock(&A.lock);
    int dir = 0, e = PRN_FSE_NOENT;
    uint64_t size = 0, mtime = 0;
    if (serving()) e = v_stat(rel, &dir, &size, &mtime);
    pthread_mutex_unlock(&A.lock);
    if (e) return err_cellfs(e);
    if (sb) fill_cellfs_stat(sb, dir, size, mtime);
    return CELL_FS_SUCCEEDED;
}

CellFsErrno __real_cellFsOpendir(const char *, int *);
CellFsErrno __wrap_cellFsOpendir(const char *path, int *fd)
{
    const char *sp = staged_path(path);
    if (sp) return __real_cellFsOpendir(sp, fd);
    const char *rel = host_rel(path);
    if (!rel) return __real_cellFsOpendir(path, fd);
    pthread_mutex_lock(&A.lock);
    int s, e = serving() ? v_open(rel, 1, &s) : PRN_FSE_NOENT;
    pthread_mutex_unlock(&A.lock);
    if (e) return err_cellfs(e);
    if (fd) *fd = VFD_BASE + s;
    return CELL_FS_SUCCEEDED;
}

CellFsErrno __real_cellFsReaddir(int, CellFsDirent *, uint64_t *);
CellFsErrno __wrap_cellFsReaddir(int fd, CellFsDirent *dir, uint64_t *nread)
{
    if (!IS_VFD(fd)) return __real_cellFsReaddir(fd, dir, nread);
    pthread_mutex_lock(&A.lock);
    vfile *v = slot_of(fd);
    CellFsErrno r = CELL_FS_EBADF;
    if (v && v->dir && dir) {
        uint8_t type;
        uint64_t size;
        int more = v_next(v, &type, &size, dir->d_name, sizeof dir->d_name);
        dir->d_type = more ? (type == PRN_FS_TYPE_DIR ? CELL_FS_TYPE_DIRECTORY : CELL_FS_TYPE_REGULAR) : 0;
        dir->d_namlen = more ? (uint8_t)strlen(dir->d_name) : 0;
        if (!more) dir->d_name[0] = 0;
        if (nread) *nread = more ? sizeof *dir : 0;
        r = CELL_FS_SUCCEEDED;
    }
    pthread_mutex_unlock(&A.lock);
    return r;
}

CellFsErrno __real_cellFsClosedir(int);
CellFsErrno __wrap_cellFsClosedir(int fd)
{
    if (!IS_VFD(fd)) return __real_cellFsClosedir(fd);
    pthread_mutex_lock(&A.lock);
    vfile *v = slot_of(fd);
    if (v && v->dir) v_close(v);
    pthread_mutex_unlock(&A.lock);
    return v ? CELL_FS_SUCCEEDED : CELL_FS_EBADF;
}

/* ---- librt (fopen, open, stat, opendir) ---- */
int __real___librt_open_r(struct _reent *, const char *, int, int);
int __wrap___librt_open_r(struct _reent *r, const char *file, int flags, int mode)
{
    const char *sp = staged_path(file);
    if (sp) return __real___librt_open_r(r, sp, flags, mode);
    const char *rel = host_rel(file);
    if (!rel) return __real___librt_open_r(r, file, flags, mode);
    pthread_mutex_lock(&A.lock);
    int s = -1, e;
    if (!serving()) e = PRN_FSE_NOENT;
    else if ((flags & O_ACCMODE) != O_RDONLY || (flags & (O_CREAT | O_TRUNC))) e = 1;   /* EROFS below */
    else e = v_open(rel, 0, &s);
    pthread_mutex_unlock(&A.lock);
    if (e) { r->_errno = e == 1 ? EROFS : err_errno(e); return -1; }
    return VFD_BASE + s;
}

_ssize_t __real___librt_read_r(struct _reent *, int, void *, size_t);
_ssize_t __wrap___librt_read_r(struct _reent *r, int fd, void *ptr, size_t len)
{
    if (!IS_VFD(fd)) return __real___librt_read_r(r, fd, ptr, len);
    pthread_mutex_lock(&A.lock);
    vfile *v = slot_of(fd);
    int64_t n = v && !v->dir ? v_read(v, ptr, len) : PRN_FSE_BADF;
    pthread_mutex_unlock(&A.lock);
    if (n < 0) { r->_errno = err_errno((int)n); return -1; }
    return (_ssize_t)n;
}

int __real___librt_close_r(struct _reent *, int);
int __wrap___librt_close_r(struct _reent *r, int fd)
{
    if (!IS_VFD(fd)) return __real___librt_close_r(r, fd);
    pthread_mutex_lock(&A.lock);
    vfile *v = slot_of(fd);
    if (v) v_close(v);
    pthread_mutex_unlock(&A.lock);
    if (!v) { r->_errno = EBADF; return -1; }
    return 0;
}

_off_t __real___librt_lseek_r(struct _reent *, int, _off_t, int);
_off_t __wrap___librt_lseek_r(struct _reent *r, int fd, _off_t pos, int dir)
{
    if (!IS_VFD(fd)) return __real___librt_lseek_r(r, fd, pos, dir);
    pthread_mutex_lock(&A.lock);
    vfile *v = slot_of(fd);
    int64_t p = v && !v->dir ? v_seek(v, pos, dir) : -1;
    pthread_mutex_unlock(&A.lock);
    if (p < 0) { r->_errno = v ? EINVAL : EBADF; return -1; }
    return (_off_t)p;
}

_off64_t __real___librt_lseek64_r(struct _reent *, int, _off64_t, int);
_off64_t __wrap___librt_lseek64_r(struct _reent *r, int fd, _off64_t pos, int dir)
{
    if (!IS_VFD(fd)) return __real___librt_lseek64_r(r, fd, pos, dir);
    pthread_mutex_lock(&A.lock);
    vfile *v = slot_of(fd);
    int64_t p = v && !v->dir ? v_seek(v, pos, dir) : -1;
    pthread_mutex_unlock(&A.lock);
    if (p < 0) { r->_errno = v ? EINVAL : EBADF; return -1; }
    return (_off64_t)p;
}

static int fstat_v(struct _reent *r, int fd, struct stat *st)
{
    pthread_mutex_lock(&A.lock);
    vfile *v = slot_of(fd);
    if (v && st) fill_stat(st, v->dir, v->size, v->mtime);
    pthread_mutex_unlock(&A.lock);
    if (!v) { r->_errno = EBADF; return -1; }
    return 0;
}

int __real___librt_fstat_r(struct _reent *, int, struct stat *);
int __wrap___librt_fstat_r(struct _reent *r, int fd, struct stat *st)
{
    return IS_VFD(fd) ? fstat_v(r, fd, st) : __real___librt_fstat_r(r, fd, st);
}

int __real___librt_fstat64_r(struct _reent *, int, struct stat *);
int __wrap___librt_fstat64_r(struct _reent *r, int fd, struct stat *st)
{
    return IS_VFD(fd) ? fstat_v(r, fd, st) : __real___librt_fstat64_r(r, fd, st);
}

static int stat_v(struct _reent *r, const char *rel, struct stat *st)
{
    pthread_mutex_lock(&A.lock);
    int dir = 0, e = PRN_FSE_NOENT;
    uint64_t size = 0, mtime = 0;
    if (serving()) e = v_stat(rel, &dir, &size, &mtime);
    pthread_mutex_unlock(&A.lock);
    if (e) { r->_errno = err_errno(e); return -1; }
    if (st) fill_stat(st, dir, size, mtime);
    return 0;
}

int __real___librt_stat_r(struct _reent *, const char *, struct stat *);
int __wrap___librt_stat_r(struct _reent *r, const char *path, struct stat *st)
{
    const char *sp = staged_path(path);
    if (sp) return __real___librt_stat_r(r, sp, st);
    const char *rel = host_rel(path);
    return rel ? stat_v(r, rel, st) : __real___librt_stat_r(r, path, st);
}

int __real___librt_stat64_r(struct _reent *, const char *, struct stat *);
int __wrap___librt_stat64_r(struct _reent *r, const char *path, struct stat *st)
{
    const char *sp = staged_path(path);
    if (sp) return __real___librt_stat64_r(r, sp, st);
    const char *rel = host_rel(path);
    return rel ? stat_v(r, rel, st) : __real___librt_stat64_r(r, path, st);
}

/* Host directories through librt: a DIR of our own whose dd_fd is the virtual descriptor. */
DIR *__real___librt_opendir_r(struct _reent *, const char *);
DIR *__wrap___librt_opendir_r(struct _reent *r, const char *path)
{
    const char *sp = staged_path(path);
    if (sp) return __real___librt_opendir_r(r, sp);
    const char *rel = host_rel(path);
    if (!rel) return __real___librt_opendir_r(r, path);
    DIR *d = calloc(1, sizeof *d + sizeof(struct dirent));
    if (!d) { r->_errno = ENOMEM; return NULL; }
    pthread_mutex_lock(&A.lock);
    int s, e = serving() ? v_open(rel, 1, &s) : PRN_FSE_NOENT;
    pthread_mutex_unlock(&A.lock);
    if (e) { free(d); r->_errno = err_errno(e); return NULL; }
    d->dd_fd = VFD_BASE + s;
    d->dd_buf = (char *)(d + 1);
    return d;
}

static int next_v(DIR *d, struct dirent *ent)
{
    pthread_mutex_lock(&A.lock);
    vfile *v = slot_of(d->dd_fd);
    uint8_t type = 0;
    uint64_t size = 0;
    int more = v && v->dir && v_next(v, &type, &size, ent->d_name, sizeof ent->d_name);
    pthread_mutex_unlock(&A.lock);
    if (!more) return 0;
    ent->d_namlen = (uint16_t)strlen(ent->d_name);
    ent->d_type = type == PRN_FS_TYPE_DIR ? DT_DIR : DT_REG;
    ent->d_reclen = sizeof *ent;
    ent->d_seekoff = (uint64_t)d->dd_seek++;
    return 1;
}

struct dirent *__real___librt_readdir_r(struct _reent *, DIR *);
struct dirent *__wrap___librt_readdir_r(struct _reent *r, DIR *d)
{
    if (!d || !IS_VFD(d->dd_fd)) return __real___librt_readdir_r(r, d);
    struct dirent *ent = (struct dirent *)d->dd_buf;
    return next_v(d, ent) ? ent : NULL;
}

int __real___librt_readdir_r_r(struct _reent *, DIR *, struct dirent *, struct dirent **);
int __wrap___librt_readdir_r_r(struct _reent *r, DIR *d, struct dirent *entry, struct dirent **result)
{
    if (!d || !IS_VFD(d->dd_fd)) return __real___librt_readdir_r_r(r, d, entry, result);
    *result = next_v(d, entry) ? entry : NULL;
    return 0;
}

int __real___librt_closedir_r(struct _reent *, DIR *);
int __wrap___librt_closedir_r(struct _reent *r, DIR *d)
{
    if (!d || !IS_VFD(d->dd_fd)) return __real___librt_closedir_r(r, d);
    pthread_mutex_lock(&A.lock);
    vfile *v = slot_of(d->dd_fd);
    if (v) v_close(v);
    pthread_mutex_unlock(&A.lock);
    free(d);
    return 0;
}

void __real___librt_rewinddir_r(struct _reent *, DIR *);
void __wrap___librt_rewinddir_r(struct _reent *r, DIR *d)
{
    if (!d || !IS_VFD(d->dd_fd)) { __real___librt_rewinddir_r(r, d); return; }
    pthread_mutex_lock(&A.lock);
    vfile *v = slot_of(d->dd_fd);
    if (v) v->next = 0;
    d->dd_seek = 0;
    pthread_mutex_unlock(&A.lock);
}

void __real___librt_seekdir_r(struct _reent *, DIR *, long int);
void __wrap___librt_seekdir_r(struct _reent *r, DIR *d, long int loc)
{
    if (!d || !IS_VFD(d->dd_fd)) { __real___librt_seekdir_r(r, d, loc); return; }
    pthread_mutex_lock(&A.lock);
    vfile *v = slot_of(d->dd_fd);
    if (v && loc >= 0) v->next = (uint32_t)loc;
    d->dd_seek = loc;
    pthread_mutex_unlock(&A.lock);
}

long int __real___librt_telldir_r(struct _reent *, DIR *);
long int __wrap___librt_telldir_r(struct _reent *r, DIR *d)
{
    if (!d || !IS_VFD(d->dd_fd)) return __real___librt_telldir_r(r, d);
    return d->dd_seek;
}
