/* Linux host test for prn_net's bounded socket helpers (main API).
 *
 * Builds against tools/ps3dk-run/common/prn_net.c, prn_hmac.c, prn_sha256.c
 * with the lv2net shim (socketclose -> close).  Each case asserts return code
 * and, where a bound applies, elapsed wall time.  On failure the case name,
 * rc and elapsed are printed.
 *
 *   prn_set_timeouts(fd, recv_s, send_s)  — SO_RCVTIMEO / SO_SNDTIMEO
 *   prn_send_all(fd, p, n)               — blocking send, bounded by SO_SNDTIMEO
 *   prn_recv_all(fd, p, n)                — blocking recv; if prn_stop_check set,
 *                                            waits in PRN_STOP_SLICE_MS slices and
 *                                            fails after prn_stop_idle_ms without data
 *   prn_connect(ip, port, timeout_s)      — sets timeouts then connect()
 *   prn_send_frame / prn_recv_header      — framing
 *   prn_chan_send / prn_chan_recv          — authenticated channel
 */
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "lv2net.h"   /* force-included via -include; provides socketclose */

#include "prn_net.h"
#include "ps3dk_run_proto.h"   /* PRN_TAG, PRN_MAGIC, prn_put32/prn_get32 */

/* Wire sizes, as laid out by prn_send_frame/prn_recv_header in prn_net.c:
 * u32 magic + u8 type + u32 length, big-endian. */
#define FRAME_HDR 9

#define ONE_MB   (1u * 1024u * 1024u)
#define EIGHT_MB (8u * 1024u * 1024u)

/* ---- per-case watchdog --------------------------------------------------
 * Every case can die by hanging.  An alarm(WATCHDOG_SECS) set before each case
 * makes "hang" observable: the SIGALRM handler writes one "FAIL <name>: hung"
 * line and _exit(99).  The handler runs in a signal context: only
 * async-signal-safe calls are legal, so the full message is precomputed into
 * g_watch_msg at the moment the current case is set. */
#ifndef WATCHDOG_SECS
#define WATCHDOG_SECS 30
#endif
static const char *g_cur_case = "(init)";
static char g_watch_msg[256];
static size_t g_watch_len;

static void set_case(const char *name)
{
    g_cur_case = name;
    g_watch_len = (size_t)snprintf(g_watch_msg, sizeof g_watch_msg,
                                   "FAIL %s: hung (watchdog %d s)\n", name, WATCHDOG_SECS);
}
static void on_sigalrm(int sig)
{
    (void)sig;
    ssize_t w = write(2, g_watch_msg, g_watch_len);
    (void)w;
    _exit(99);
}
static int watchdog_install(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sigalrm;
    sigemptyset(&sa.sa_mask);
    return sigaction(SIGALRM, &sa, NULL);
}

/* Starts a case.  With names on the command line only those cases run. */
static char **g_only;
static int begin(const char *name)
{
    int wanted = !g_only[0];
    for (char **o = g_only; *o; o++) wanted |= !strcmp(*o, name);
    if (wanted) {
        alarm(0);   /* the handler must not run while its message changes */
        set_case(name);
        alarm(WATCHDOG_SECS);
    }
    return wanted;
}

static int g_failures;
static void report(const char *name, int ok, const char *why)
{
    if (ok) { printf("ok   %s\n", name); }
    else {
        printf("FAIL %s: %s\n", name, why); ++g_failures;
    }
}
static double now_ms(void) {
    struct timespec ts; if (clock_gettime(CLOCK_MONOTONIC, &ts)) return -1;
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}
static double elapsed_ms(double start_ms) { return now_ms() - start_ms; }

/* --- flag-setter at N ms --- */
static int g_flag;
static int g_stop_calls;
static int cb_stop(void) { ++g_stop_calls; return __atomic_load_n(&g_flag, __ATOMIC_SEQ_CST); }
struct flagat { long delay_ms; int *flag; };
static void *set_flag(void *arg) {
    struct flagat *f = (struct flagat *)arg;
    struct timespec d = { 0, (long)(f->delay_ms * 1000000L) };
    nanosleep(&d, NULL);
    __atomic_store_n(f->flag, 1, __ATOMIC_SEQ_CST);
    return NULL;
}

/* --- peer thread for happy path --- */
struct iopeer { int fd; size_t n; char *buf; int dir; int ready; };
static void *iopeer_thread(void *arg) {
    struct iopeer *p = (struct iopeer *)arg;
    int rc = (p->dir == 0)
        ? prn_recv_all(p->fd, p->buf, p->n)
        : prn_send_all(p->fd, p->buf, p->n);
    p->ready = rc;
    if (rc != 0) shutdown(p->fd, SHUT_RDWR);   /* do not leave the other side waiting */
    return NULL;
}

int main(int argc, char **argv)
{
    (void)argc;
    g_only = argv + 1;
    signal(SIGPIPE, SIG_IGN);
    if (watchdog_install() != 0) { perror("sigaction"); return 255; }
    setvbuf(stdout, NULL, _IOLBF, 0);
    char *big = (char *)malloc(EIGHT_MB);
    if (!big) { fprintf(stderr, "malloc 8 MiB out of memory\n"); return 255; }
    for (size_t i = 0; i < EIGHT_MB; i++) big[i] = (char)(i & 0xff);
    int sv[2];
    char chunk[4096];

    /* ---- case 1: recv timeout (SO_RCVTIMEO) ---- */
    if (begin("recv_timeout")) {
        char why[256]; why[0] = 0;
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) { report("recv_timeout", 0, strerror(errno)); goto out; }
        if (prn_set_timeouts(sv[0], 1, 0) != 0) { close(sv[0]); close(sv[1]); report("recv_timeout", 0, "prn_set_timeouts"); goto out; }
        double t0 = now_ms();
        int rc = prn_recv_all(sv[0], chunk, sizeof chunk);
        double el = elapsed_ms(t0) / 1000.0;
        int okall = (rc == -1 && el >= 0.9 && el <= 10.0);
        if (!okall) snprintf(why, sizeof why, "rc=%d el=%.3fs (expected -1 in 0.9..10.0s)", rc, el);
        close(sv[0]); close(sv[1]);
        report("recv_timeout", okall, why);
    }

    /* ---- case 2: send timeout (SO_SNDTIMEO) — stalled peer ---- */
    if (begin("send_timeout")) {
        char why[256]; why[0] = 0;
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) { report("send_timeout", 0, strerror(errno)); goto out; }
        if (prn_set_timeouts(sv[0], 0, 1) != 0) { close(sv[0]); close(sv[1]); report("send_timeout", 0, "prn_set_timeouts"); goto out; }
        double t0 = now_ms();
        int rc = prn_send_all(sv[0], big, EIGHT_MB);
        double el = elapsed_ms(t0) / 1000.0;
        int okall = (rc == -1 && el >= 0.9 && el <= 12.0);
        if (!okall) snprintf(why, sizeof why, "rc=%d el=%.3fs (expected -1 in 0.9..12.0s)", rc, el);
        close(sv[0]); close(sv[1]);
        report("send_timeout", okall, why);
    }

    /* ---- case 3: prn_stop_check returns 1 after 300 ms ---- */
    if (begin("stop_check")) {
        char why[256]; why[0] = 0;
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) { report("stop_check", 0, strerror(errno)); goto out; }
        __atomic_store_n(&g_flag, 0, __ATOMIC_SEQ_CST);
        prn_stop_check = cb_stop;
        prn_stop_idle_ms = 30000;
        struct flagat fa = { .delay_ms = 300, .flag = &g_flag };
        double t0 = now_ms();   /* before the thread, whose delay starts at once */
        pthread_t fthr;
        if (pthread_create(&fthr, NULL, set_flag, &fa) != 0) {
            prn_stop_check = NULL; close(sv[0]); close(sv[1]); report("stop_check", 0, "pthread_create"); goto out;
        }
        int rc = prn_recv_all(sv[0], chunk, sizeof chunk);
        double el = elapsed_ms(t0) / 1000.0;
        pthread_join(fthr, NULL);
        prn_stop_check = NULL;
        int okall = (rc == -1 && el >= 0.25 && el < 5.0);
        if (!okall) snprintf(why, sizeof why, "rc=%d el=%.3fs (expected -1 in 0.25..5.0s)", rc, el);
        close(sv[0]); close(sv[1]);
        report("stop_check", okall, why);
    }

    /* ---- case 4: prn_stop_idle_ms (no data, idle bound) ---- */
    if (begin("idle_bound")) {
        char why[256]; why[0] = 0;
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) { report("idle_bound", 0, strerror(errno)); goto out; }
        __atomic_store_n(&g_flag, 0, __ATOMIC_SEQ_CST);
        prn_stop_check = cb_stop;
        prn_stop_idle_ms = 3000;
        g_stop_calls = 0;
        double t0 = now_ms();
        int rc = prn_recv_all(sv[0], chunk, sizeof chunk);
        double el = elapsed_ms(t0) / 1000.0;
        prn_stop_check = NULL;
        /* One call per slice: unlike the time, the count does not depend on the machine's load. */
        const int slices = 3000 / PRN_STOP_SLICE_MS;
        int okall = (rc == -1 && g_stop_calls == slices && el >= 2.5 && el <= 12.0);
        if (!okall) snprintf(why, sizeof why, "rc=%d calls=%d el=%.3fs (expected -1, %d calls, 2.5..12.0s)", rc, g_stop_calls, el, slices);
        close(sv[0]); close(sv[1]);
        report("idle_bound", okall, why);
    }

    /* ---- case 5: happy path (1 MiB both ways) ---- */
    if (begin("happy_path")) {
        char why[256]; why[0] = 0;
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) { report("happy_path", 0, strerror(errno)); goto out; }
        char *rx = (char *)malloc(ONE_MB);
        if (!rx) { close(sv[0]); close(sv[1]); report("happy_path", 0, "malloc"); goto out; }
        int okall = 1;
        memset(rx, 0xA5, ONE_MB);   /* a failed round compares it too */
        /* direction 1: main sends 1 MiB, thread receives */
        struct iopeer p1 = { .fd = sv[1], .n = ONE_MB, .buf = rx, .dir = 0, .ready = -1 };
        pthread_t t1;
        if (pthread_create(&t1, NULL, iopeer_thread, &p1) != 0) {
            close(sv[0]); close(sv[1]); free(rx); report("happy_path", 0, "pthread_create"); goto out;
        }
        int rc_tx = prn_send_all(sv[0], big, ONE_MB);
        if (rc_tx != 0) shutdown(sv[0], SHUT_RDWR);
        (void)pthread_join(t1, NULL);
        int ok1 = (rc_tx == 0 && p1.ready == 0 && memcmp(big, rx, ONE_MB) == 0);
        if (!ok1) {
            snprintf(why, sizeof why, "round1 rc_tx=%d rc_rx=%d bytes=%d", rc_tx, p1.ready, memcmp(big, rx, ONE_MB) != 0);
            free(rx); close(sv[0]); close(sv[1]); report("happy_path", 0, why); goto out;
        }
        /* direction 2: thread sends 1 MiB, main receives.  Re-seed rx so it
           cannot pass on the bytes direction 1 already left there. */
        memset(rx, 0xA5, ONE_MB);
        struct iopeer p2 = { .fd = sv[1], .n = ONE_MB, .buf = big, .dir = 1, .ready = -1 };
        pthread_t t2;
        if (pthread_create(&t2, NULL, iopeer_thread, &p2) != 0) {
            close(sv[0]); close(sv[1]); free(rx); report("happy_path", 0, "pthread_create r2"); goto out;
        }
        int rc_rx = prn_recv_all(sv[0], rx, ONE_MB);
        (void)pthread_join(t2, NULL);
        int ok2 = (rc_rx == 0 && p2.ready == 0 && memcmp(big, rx, ONE_MB) == 0);
        if (!ok2) {
            char w2[128];
            snprintf(w2, sizeof w2, "round2 rc_tx=%d rc_rx=%d bytes=%d", p2.ready, rc_rx, memcmp(big, rx, ONE_MB) != 0);
            size_t cur = strlen(why);
            snprintf(why + cur, sizeof(why) - cur, "; %s", w2);
        }
        free(rx);
        close(sv[0]); close(sv[1]);
        okall = ok1 && ok2;
        report("happy_path", okall, why);
    }

    /* ---- case 6: plain blocking recv (prn_stop_check NULL) ---- */
    if (begin("plain_recv")) {
        char why[256]; why[0] = 0;
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) { report("plain_recv", 0, strerror(errno)); goto out; }
        prn_stop_check = NULL;
        const char msg[4] = "ab";
        char got[4];
        if (send(sv[1], msg, 2, MSG_DONTWAIT) != 2) { close(sv[0]); close(sv[1]); report("plain_recv", 0, strerror(errno)); goto out; }
        int rc = prn_recv_all(sv[0], got, 2);
        int okall = (rc == 0 && memcmp(got, msg, 2) == 0);
        if (!okall) snprintf(why, sizeof why, "rc=%d", rc);
        close(sv[0]); close(sv[1]);
        report("plain_recv", okall, why);
    }

    /* ---- case 7: connect refused ---- */
    if (begin("connect_refused")) {
        char why[256]; why[0] = 0;
        struct sockaddr_in a; socklen_t al = sizeof a;
        int lp = socket(AF_INET, SOCK_STREAM, 0);
        if (lp < 0) { snprintf(why, sizeof why, "socket: %s", strerror(errno)); report("connect_refused", 0, why); goto out; }
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET; a.sin_port = 0;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (bind(lp, (struct sockaddr *)&a, sizeof a) != 0) {
            close(lp); snprintf(why, sizeof why, "bind: %s", strerror(errno)); report("connect_refused", 0, why); goto out;
        }
        if (getsockname(lp, (struct sockaddr *)&a, &al) != 0) {
            close(lp); snprintf(why, sizeof why, "getsockname: %s", strerror(errno)); report("connect_refused", 0, why); goto out;
        }
        uint16_t port = ntohs(a.sin_port);
        /* lp stays bound without listening, so nobody else can take the port */
        double t0 = now_ms();
        int fd = prn_connect("127.0.0.1", port, 2);
        double el = elapsed_ms(t0) / 1000.0;
        int okall = (fd == -1 && el < 2.5);
        if (!okall) snprintf(why, sizeof why, "fd=%d el=%.3fs port=%u (expected -1, el < 2.5s)", fd, el, (unsigned)port);
        if (fd >= 0) close(fd);
        close(lp);
        report("connect_refused", okall, why);
    }

    /* ---- case 7b: connect to a listening port ---- */
    if (begin("connect_ok")) {
        char why[256]; why[0] = 0;
        struct sockaddr_in a; socklen_t al = sizeof a;
        int fd = -1, lp = socket(AF_INET, SOCK_STREAM, 0);
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int ready = lp >= 0 && bind(lp, (struct sockaddr *)&a, sizeof a) == 0 && listen(lp, 1) == 0 &&
                    getsockname(lp, (struct sockaddr *)&a, &al) == 0;
        if (!ready) snprintf(why, sizeof why, "listener: %s", strerror(errno));
        else if ((fd = prn_connect("127.0.0.1", ntohs(a.sin_port), 10)) < 0)
            snprintf(why, sizeof why, "fd=%d (expected a socket)", fd);
        if (fd >= 0) close(fd);
        if (lp >= 0) close(lp);
        report("connect_ok", fd >= 0, why);
    }

    /* ---- case 8: framing round-trip ---- */
    if (begin("framing")) {
        char why[256]; why[0] = 0;
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) { report("framing", 0, strerror(errno)); goto out; }
        uint8_t payload[64];
        for (int i = 0; i < 64; i++) payload[i] = (uint8_t)(i ^ 0x5a);
        if (prn_send_frame(sv[0], 0x42, payload, sizeof payload) != 0) {
            close(sv[0]); close(sv[1]); report("framing", 0, "prn_send_frame"); goto out;
        }
        uint8_t type; uint32_t len;
        if (prn_recv_header(sv[1], &type, &len) != 0) {
            close(sv[0]); close(sv[1]); report("framing", 0, "prn_recv_header"); goto out;
        }
        uint8_t rx[64];
        if (len != sizeof payload) {
            snprintf(why, sizeof why, "len=%u (expected 64)", len);
            close(sv[0]); close(sv[1]); report("framing", 0, why); goto out;
        }
        if (prn_recv_all(sv[1], rx, len) != 0) {
            close(sv[0]); close(sv[1]); report("framing", 0, "prn_recv_all payload"); goto out;
        }
        int okall = (type == 0x42 && len == sizeof payload && memcmp(payload, rx, len) == 0);
        if (!okall) snprintf(why, sizeof why, "type=%u len=%u bytes=%d", type, len, memcmp(payload, rx, sizeof payload) != 0);
        close(sv[0]); close(sv[1]);
        report("framing", okall, why);
    }

    /* ---- case 9: chan auth round-trip ---- */
    if (begin("chan_auth")) {
        char why[256]; why[0] = 0;
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) { report("chan_auth", 0, strerror(errno)); goto out; }
        uint8_t key[32];
        for (int i = 0; i < 32; i++) key[i] = (uint8_t)(i * 7 + 1);
        prn_chan sender = { .fd = sv[0], .out_dir = 1, .in_dir = 0, .out_seq = 0, .in_seq = 0 };
        prn_chan receiver = { .fd = sv[1], .out_dir = 0, .in_dir = 1, .out_seq = 0, .in_seq = 0 };
        memcpy(sender.key, key, 32);
        memcpy(receiver.key, key, 32);
        uint8_t payload[128];
        for (int i = 0; i < 128; i++) payload[i] = (uint8_t)(i ^ 0xc3);
        if (prn_chan_send(&sender, 0x33, payload, sizeof payload) != 0) {
            close(sv[0]); close(sv[1]); report("chan_auth", 0, "prn_chan_send"); goto out;
        }
        uint8_t type = 0; uint8_t rx[128] = {0}; uint32_t n = 0;
        if (prn_chan_recv(&receiver, &type, rx, sizeof rx, &n) != 0) {
            close(sv[0]); close(sv[1]); report("chan_auth", 0, "prn_chan_recv"); goto out;
        }
        int okall = (type == 0x33 && n == sizeof payload && memcmp(payload, rx, n) == 0);
        if (!okall) snprintf(why, sizeof why, "type=%u n=%u bytes=%d", type, n, memcmp(payload, rx, sizeof payload) != 0);
        close(sv[0]); close(sv[1]);
        report("chan_auth", okall, why);
    }

    /* ---- case 10: chan auth wrong key ---- */
    if (begin("chan_wrong_key")) {
        char why[256]; why[0] = 0;
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) { report("chan_wrong_key", 0, strerror(errno)); goto out; }
        uint8_t key[32];
        for (int i = 0; i < 32; i++) key[i] = (uint8_t)(i * 3 + 2);
        prn_chan sender = { .fd = sv[0], .out_dir = 1, .in_dir = 0, .out_seq = 0, .in_seq = 0 };
        prn_chan receiver = { .fd = sv[1], .out_dir = 0, .in_dir = 1, .out_seq = 0, .in_seq = 0 };
        memcpy(sender.key, key, 32);
        memcpy(receiver.key, key, 32);
        uint8_t payload[64];
        for (int i = 0; i < 64; i++) payload[i] = (uint8_t)(i ^ 0x99);
        if (prn_chan_send(&sender, 0x55, payload, sizeof payload) != 0) {
            close(sv[0]); close(sv[1]); report("chan_wrong_key", 0, "prn_chan_send"); goto out;
        }
        prn_chan wrong_receiver = { .fd = sv[1], .out_dir = 0, .in_dir = 1, .out_seq = 0, .in_seq = 0 };
        uint8_t wrong_key[32];
        for (int i = 0; i < 32; i++) wrong_key[i] = (uint8_t)(i * 5 + 3);
        memcpy(wrong_receiver.key, wrong_key, 32);
        uint8_t type = 0; uint8_t rx[64] = {0}; uint32_t n = 0;
        int rc = prn_chan_recv(&wrong_receiver, &type, rx, sizeof rx, &n);
        int okall = (rc == -1);
        if (!okall) snprintf(why, sizeof why, "rc=%d (expected -1: wrong key)", rc);
        close(sv[0]); close(sv[1]);
        report("chan_wrong_key", okall, why);
    }


    /* ---- cases 11/12: chan tamper, one loop, two rounds ---- */
    for (int flip = 1; flip >= 0; flip--) {
        const char *name = flip ? "chan_tamper" : "chan_tamper_no_flip";
        if (begin(name)) {
            char why[256]; why[0] = 0;
            int sv[2];
            if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) { report(name, 0, strerror(errno)); goto out; }
            uint8_t key[32];
            for (int i = 0; i < 32; i++) key[i] = (uint8_t)(i * 7 + 1);
            prn_chan sender = { .fd = sv[0], .out_dir = 1, .in_dir = 0, .out_seq = 0, .in_seq = 0 };
            memcpy(sender.key, key, 32);
            uint8_t payload[64];
            for (int i = 0; i < 64; i++) payload[i] = (uint8_t)(i ^ 0xc3);
            if (prn_chan_send(&sender, 0x77, payload, sizeof payload) != 0) {
                close(sv[0]); close(sv[1]); report(name, 0, "prn_chan_send"); goto out;
            }
            uint8_t wire[FRAME_HDR + 64 + PRN_TAG];
            if (prn_recv_all(sv[1], wire, sizeof wire) != 0) {
                close(sv[0]); close(sv[1]); report(name, 0, "prn_recv_all wire"); goto out;
            }
            if (flip) wire[FRAME_HDR] ^= 0xff;
            int sv2[2];
            if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv2) != 0) { close(sv[0]); close(sv[1]); report(name, 0, "socketpair2"); goto out; }
            if (prn_send_all(sv2[0], wire, sizeof wire) != 0) { close(sv[0]); close(sv[1]); close(sv2[0]); close(sv2[1]); report(name, 0, "prn_send_all"); goto out; }
            prn_chan receiver = { .fd = sv2[1], .out_dir = 0, .in_dir = 1, .out_seq = 0, .in_seq = 0 };
            memcpy(receiver.key, key, 32);
            uint8_t type = 0; uint8_t rx[64] = {0}; uint32_t n = 0;
            int rc = prn_chan_recv(&receiver, &type, rx, sizeof rx, &n);
            int okall;
            if (flip) {
                okall = (rc == -1);
                if (!okall) snprintf(why, sizeof why, "rc=%d (expected -1: tampered payload)", rc);
            } else {
                okall = (rc == 0 && type == 0x77 && n == sizeof payload && memcmp(payload, rx, n) == 0);
                if (!okall) snprintf(why, sizeof why, "rc=%d type=%u n=%u (expected 0, 0x77, 64, match)", rc, type, n);
            }
            close(sv[0]); close(sv[1]); close(sv2[0]); close(sv2[1]);
            report(name, okall, why);
        }
    }

out:
    alarm(0);
    free(big);
    printf("%d failures\n", g_failures);
    return g_failures;
}
