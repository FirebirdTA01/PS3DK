/* Linux host test for the /app_home wrappers of the loader hook (ps3dk_run_appfs.c).
 *
 * A program linked with the hook may run without the loader: from RPCS3, from the XMB, from another loader.
 * Then every /app_home path belongs to the system and must reach the real call unchanged.  While a host serves
 * the data, no such path may reach the real call, and that stays so when the connection breaks.
 *
 * The source is included, so that the test can set the state of the connection. */
#include "ps3dk_run_appfs.c"
#include <assert.h>

static int link_rc, host_up, staged_dir;          /* what the fakes answer */
static int real_calls, connects;
static char real_path[1300];

static void saw(const char *p) { real_calls++; snprintf(real_path, sizeof real_path, "%s", p); }

int ps3dk_run_hook__fs_link(char ip[16], uint16_t *port, uint8_t kr[32], uint32_t *run)
{
    strcpy(ip, "127.0.0.1"); *port = 1; memset(kr, 0, 32); *run = 7;
    return link_rc;
}
/* The connection: the host accepts and then closes when host_up is 0, as one without --app-home does. */
int prn_connect(const char *ip, uint16_t port, int s) { (void)ip; (void)port; (void)s; connects++; return 1000; }
int prn_send_all(int fd, const void *p, size_t n) { (void)fd; (void)p; (void)n; return host_up ? 0 : -1; }
int prn_recv_all(int fd, void *p, size_t n) { (void)fd; (void)p; (void)n; return -1; }
int prn_recv_header(int fd, uint8_t *t, uint32_t *n) { (void)fd; (void)t; (void)n; return -1; }
int prn_tag_diff(const uint8_t a[32], const uint8_t b[32]) { return memcmp(a, b, 32) != 0; }
void prn_tag(const uint8_t k[32], uint8_t d, uint32_t s, uint8_t t, const uint8_t *p, uint32_t n, uint8_t out[32])
{ (void)k; (void)d; (void)s; (void)t; (void)p; (void)n; memset(out, 0, 32); }

/* The real calls. */
CellFsErrno __real_cellFsOpen(const char *p, int f, int *fd, const void *a, uint64_t n)
{ (void)f; (void)a; (void)n; saw(p); *fd = 5; return 0; }
CellFsErrno __real_cellFsStat(const char *p, CellFsStat *sb)
{
    if (!strncmp(p, PRN_RUNS_DIR, sizeof PRN_RUNS_DIR - 1) && !strcmp(strrchr(p, '/'), "/app_home")) {
        sb->st_mode = CELL_FS_S_IFDIR;            /* the hook's own look for staged data */
        return staged_dir ? 0 : CELL_FS_ENOENT;
    }
    saw(p); return 0;
}
CellFsErrno __real_cellFsOpendir(const char *p, int *fd) { saw(p); *fd = 5; return 0; }
int __real___librt_open_r(struct _reent *r, const char *p, int f, int m) { (void)r; (void)f; (void)m; saw(p); return 5; }
int __real___librt_stat_r(struct _reent *r, const char *p, struct stat *s) { (void)r; (void)s; saw(p); return 0; }
int __real___librt_stat64_r(struct _reent *r, const char *p, struct stat *s) { (void)r; (void)s; saw(p); return 0; }
static DIR real_dir = { .dd_fd = 5 };
DIR *__real___librt_opendir_r(struct _reent *r, const char *p) { (void)r; saw(p); return &real_dir; }
int __real_cellGameContentPermit(char *c, char *u) { strcpy(c, "/real"); strcpy(u, "/real/USRDIR"); return 0; }
/* Not reached by this test. */
CellFsErrno __real_cellFsRead(int a, void *b, uint64_t c, uint64_t *d) { (void)a; (void)b; (void)c; (void)d; abort(); }
CellFsErrno __real_cellFsClose(int a) { (void)a; abort(); }
CellFsErrno __real_cellFsLseek(int a, int64_t b, int c, uint64_t *d) { (void)a; (void)b; (void)c; (void)d; abort(); }
CellFsErrno __real_cellFsFstat(int a, CellFsStat *b) { (void)a; (void)b; abort(); }
CellFsErrno __real_cellFsReaddir(int a, CellFsDirent *b, uint64_t *c) { (void)a; (void)b; (void)c; abort(); }
CellFsErrno __real_cellFsClosedir(int a) { (void)a; abort(); }
_ssize_t __real___librt_read_r(struct _reent *r, int a, void *b, size_t c) { (void)r; (void)a; (void)b; (void)c; abort(); }
int __real___librt_close_r(struct _reent *r, int a) { (void)r; (void)a; abort(); }
_off_t __real___librt_lseek_r(struct _reent *r, int a, _off_t b, int c) { (void)r; (void)a; (void)b; (void)c; abort(); }
_off64_t __real___librt_lseek64_r(struct _reent *r, int a, _off64_t b, int c) { (void)r; (void)a; (void)b; (void)c; abort(); }
int __real___librt_fstat_r(struct _reent *r, int a, struct stat *b) { (void)r; (void)a; (void)b; abort(); }
int __real___librt_fstat64_r(struct _reent *r, int a, struct stat *b) { (void)r; (void)a; (void)b; abort(); }
struct dirent *__real___librt_readdir_r(struct _reent *r, DIR *d) { (void)r; (void)d; abort(); }
int __real___librt_readdir_r_r(struct _reent *r, DIR *d, struct dirent *e, struct dirent **o) { (void)r; (void)d; (void)e; (void)o; abort(); }
int __real___librt_closedir_r(struct _reent *r, DIR *d) { (void)r; (void)d; abort(); }
void __real___librt_rewinddir_r(struct _reent *r, DIR *d) { (void)r; (void)d; abort(); }
void __real___librt_seekdir_r(struct _reent *r, DIR *d, long int l) { (void)r; (void)d; (void)l; abort(); }
long int __real___librt_telldir_r(struct _reent *r, DIR *d) { (void)r; (void)d; abort(); }

static const char *const name[7] = { "cellFsOpen", "cellFsStat", "cellFsOpendir", "open", "stat", "stat64", "opendir" };
/* Calls wrapper n; 1 when it succeeded, 0 when it said "not found", -1 for another failure. */
static int call(int n, const char *path)
{
    struct _reent r = { 0 };
    CellFsStat cs;
    struct stat st;
    int fd = 0, e;
    if (n < 3) {
        e = n == 0 ? __wrap_cellFsOpen(path, 0, &fd, NULL, 0) : n == 1 ? __wrap_cellFsStat(path, &cs)
                                                              : __wrap_cellFsOpendir(path, &fd);
        return e == 0 ? 1 : e == CELL_FS_ENOENT ? 0 : -1;
    }
    e = n == 3 ? __wrap___librt_open_r(&r, path, O_RDONLY, 0) < 0 : n == 4 ? __wrap___librt_stat_r(&r, path, &st) != 0
      : n == 5 ? __wrap___librt_stat64_r(&r, path, &st) != 0 : __wrap___librt_opendir_r(&r, path) == NULL;
    return !e ? 1 : r._errno == ENOENT ? 0 : -1;
}

static int fails;
static void check(int ok, const char *what, const char *fn)
{
    printf("%s %s: %s\n", ok ? "ok  " : "FAIL", what, fn);
    fails += !ok;
}

static void begin(int link, int dir)
{
    memset(A.f, 0, sizeof A.f);
    free(A.buf); A.buf = NULL;
    A.fd = -1; A.state = 0; A.lost = 0; staged_state = 0;
    link_rc = link; staged_dir = dir; host_up = 0; connects = 0;
}

static pthread_barrier_t gate;
static void *first_call(void *out)
{
    pthread_barrier_wait(&gate);
    *(int *)out = call(6, "/app_home/../x");      /* staged: no real call, so the fakes are not shared */
    return NULL;
}

int main(void)
{
    static char too_long[1250];
    memset(too_long, 'a', sizeof too_long - 1);
    memcpy(too_long, "/app_home/", 10);
    const char *const p = "/app_home/data/../tune.vag";
    for (int n = 0; n < 7; n++) {
        begin(-1, 0); real_calls = 0;
        int got = call(n, p);
        check(got == 1 && real_calls == 1 && !strcmp(real_path, p) && !connects, "no loader, the real call", name[n]);

        begin(0, 0); real_calls = 0;
        got = call(n, p);
        check(got == 1 && real_calls == 1 && !strcmp(real_path, p) && connects == 1, "loader without --app-home, the real call", name[n]);

        begin(0, 1); real_calls = 0;
        got = call(n, p);
        check(got == 1 && real_calls == 1 && !strcmp(real_path, PRN_RUNS_DIR "/7/app_home/tune.vag") && !connects, "staged, the placed file", name[n]);

        /* A host serves; the connection breaks at this request, and the next call finds it broken. */
        begin(0, 0); A.state = 1; A.fd = 1000; A.buf = malloc(PRN_MAX_FRAME); staged_state = -1; real_calls = 0;
        got = call(n, p);
        check(got == -1 && real_calls == 0, "connection breaks, an error", name[n]);
        got = call(n, p);
        check(got == 0 && real_calls == 0 && !connects, "after the break, not found", name[n]);

        /* Names that no app home can hold: one climbs out of it, one is too long. */
        for (int k = 0; k < 2; k++) {
            const char *bad = k ? too_long : "/app_home/../x";
            begin(0, 1); real_calls = 0;
            got = call(n, bad);
            check(got == 0 && real_calls == 0, k ? "staged, a name too long" : "staged, a climbing path", name[n]);
            begin(-1, 0); real_calls = 0;
            got = call(n, bad);
            check(got == 1 && real_calls == 1 && !strcmp(real_path, bad), k ? "no loader, a long name" : "no loader, a climbing path", name[n]);
        }

        begin(-1, 0); real_calls = 0;
        got = call(n, "/app_homes/x");
        check(got == 1 && real_calls == 1 && !strcmp(real_path, "/app_homes/x"), "another path, the real call", name[n]);
    }
    /* Writing: refused while a host serves, the system's business without one. */
    int fd = 0;
    struct _reent r = { 0 };
    begin(0, 0); A.state = 1; A.fd = 1000; staged_state = -1; real_calls = 0;
    check(__wrap_cellFsOpen(p, CELL_FS_O_WRONLY, &fd, NULL, 0) == CELL_FS_EROFS && !real_calls, "host serves, writing refused", "cellFsOpen");
    check(__wrap___librt_open_r(&r, p, O_WRONLY, 0) == -1 && r._errno == EROFS && !real_calls, "host serves, writing refused", "open");
    begin(-1, 0); real_calls = 0;
    check(__wrap_cellFsOpen(p, CELL_FS_O_WRONLY, &fd, NULL, 0) == 0 && real_calls == 1, "no loader, writing", "cellFsOpen");
    check(__wrap___librt_open_r(&r, p, O_WRONLY, 0) == 5 && real_calls == 2, "no loader, writing", "open");
    /* Eight threads make the first call of the run together. */
    pthread_t t[8];
    int out[8], good = 0;
    begin(0, 1); real_calls = 0;
    pthread_barrier_init(&gate, NULL, 8);
    for (int i = 0; i < 8; i++) assert(pthread_create(&t[i], NULL, first_call, &out[i]) == 0);
    for (int i = 0; i < 8; i++) { pthread_join(t[i], NULL); good += out[i] == 0; }
    check(good == 8 && !real_calls && !connects && staged_state == 1, "eight first calls together", "opendir");
    printf("ps3dk-run-appfs: %d failed\n", fails);
    return fails != 0;
}
