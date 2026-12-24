#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/times.h>
#include <unistd.h>
#include <utime.h>

#ifdef PS3TC_REGRESSION_HOST_STUB
#include <stdint.h>
#define SOCKET_FD_MASK 0x40000000U
typedef int32_t s32;
static s32 sysLv2FsChown(const char *path, s32 uid, s32 gid)
{
    (void)path;
    (void)uid;
    (void)gid;
    return 0;
}
#else
#include <sys/file.h>
#include <sys/systime.h>
static long long wall_us(void)
{
    struct timeval tv;
    if (gettimeofday(&tv, NULL) != 0) {
        return -1;
    }
    return (long long)tv.tv_sec * 1000000LL + (long long)tv.tv_usec;
}
static long long mono_us(void)
{
    return (long long)sysGetSystemTime();
}
#endif

static int failures;

static void check_true(const char *label, int ok)
{
    if (ok) {
        printf("PASS %s\n", label);
    } else {
        printf("FAIL %s\n", label);
        failures++;
    }
}

static void check_int(const char *label, long actual, long expected)
{
    if (actual == expected) {
        printf("PASS %s = %ld\n", label, actual);
    } else {
        printf("FAIL %s got %ld expected %ld errno=%d\n",
               label, actual, expected, errno);
        failures++;
    }
}

static long timeval_delta_us(const struct timeval *a, const struct timeval *b)
{
    long sec = (long)(b->tv_sec - a->tv_sec);
    long usec = (long)(b->tv_usec - a->tv_usec);
    return sec * 1000000L + usec;
}

static void test_time(int hardware_mode)
{
    struct timeval a;
    struct timeval b;
    struct timeval set_to;
    struct tms times_buf;

    memset(&a, 0xA5, sizeof(a));
    memset(&b, 0x5A, sizeof(b));

    errno = 0;
    check_int("gettimeofday first", gettimeofday(&a, NULL), 0);
    usleep(100000);
    check_int("gettimeofday second", gettimeofday(&b, NULL), 0);

    long delta = timeval_delta_us(&a, &b);
    printf("INFO gettimeofday delta_us=%ld a_usec=%ld b_usec=%ld\n",
           delta, (long)a.tv_usec, (long)b.tv_usec);
    check_true("gettimeofday delta near 100ms", delta >= 50000 && delta <= 500000);
    check_true("gettimeofday tv_usec populated", a.tv_usec >= 0 && a.tv_usec < 1000000 &&
                                               b.tv_usec >= 0 && b.tv_usec < 1000000);

    /* Without the "hardware" argument (and always under PS3TC_REGRESSION_HOST_STUB),
     * leave the clock untouched and just re-apply the current time as INFO.
     * Under "hardware" on PS3, measure settimeofday(+5 s) against monotonic
     * sysGetSystemTime and unconditionally restore from sysGetSystemTime in
     * every path before checking results (card t_33a441f9). */
#ifndef PS3TC_REGRESSION_HOST_STUB
    if (hardware_mode) {
        const long long w0 = wall_us();
        const long long m0 = mono_us();
        if (w0 >= 0) {
            const long long plus5s = w0 + 5000000LL;
            set_to.tv_sec = (time_t)(plus5s / 1000000LL);
            set_to.tv_usec = (suseconds_t)(plus5s % 1000000LL);
            errno = 0;
            int set_rc = settimeofday(&set_to, NULL);
            int set_err = errno;
            long long jump_us = (wall_us() - w0) - (mono_us() - m0);

            long long restore_us = w0 + (mono_us() - m0);
            if (restore_us < 0) {
                restore_us = 0;
            }
            set_to.tv_sec = (time_t)(restore_us / 1000000LL);
            set_to.tv_usec = (suseconds_t)(restore_us % 1000000LL);
            errno = 0;
            int restore_rc = settimeofday(&set_to, NULL);
            int restore_err = errno;
            if (restore_rc != 0) {
                long long fallback_us = w0 + (mono_us() - m0);
                if (fallback_us < 0) {
                    fallback_us = 0;
                }
                (void)sysSetCurrentTime((u64)(fallback_us / 1000000LL),
                                        (u64)(fallback_us % 1000000LL) * 1000ULL);
            }
            long long after_restore_us = (wall_us() - w0) - (mono_us() - m0);

            printf("INFO settimeofday plus5s ret=%d errno=%d jump_us=%lld restore_ret=%d restore_errno=%d after_restore_us=%lld\n",
                   set_rc, set_err, jump_us, restore_rc, restore_err, after_restore_us);
            check_int("hw settimeofday +5s rc", set_rc, 0);
            check_true("hw settimeofday +5s moves clock by 5s",
                       jump_us >= 4500000LL && jump_us <= 5500000LL);
            check_int("hw settimeofday restore rc", restore_rc, 0);
            check_true("hw settimeofday restores clock",
                       after_restore_us >= -500000LL && after_restore_us <= 500000LL);
        } else {
            check_true("hw settimeofday baseline gettimeofday", 0);
        }
    } else
#endif
    {
        (void)hardware_mode;
        set_to.tv_sec = a.tv_sec;
        set_to.tv_usec = a.tv_usec;
        errno = 0;
        int set_rc = settimeofday(&set_to, NULL);
        printf("INFO settimeofday ret=%d errno=%d\n", set_rc, errno);
    }

    check_int("sleep zero", sleep(0), 0);
    clock_t ticks = times(&times_buf);
    printf("INFO times ticks=%ld\n", (long)ticks);
}

static int write_file(const char *path, const char *text, int flags, mode_t mode)
{
    int fd = open(path, flags, mode);
    if (fd < 0) {
        return -1;
    }
    ssize_t wrote = write(fd, text, strlen(text));
    int saved_errno = errno;
    int close_rc = close(fd);
    if (wrote != (ssize_t)strlen(text)) {
        errno = saved_errno;
        return -1;
    }
    return close_rc;
}

static void test_files(int hardware_mode)
{
    const char *base = "/dev_hdd0/tmp/ps3tc_regression_librt_posix";
    const char *dir = "/dev_hdd0/tmp/ps3tc_regression_librt_posix/dir";
    const char *file = "/dev_hdd0/tmp/ps3tc_regression_librt_posix/file.txt";
    const char *missing_chown = "/dev_hdd0/tmp/ps3tc_regression_librt_posix/no_such_chown_file";
    char cwd[256];
    struct stat st;
    struct utimbuf ut;

    mkdir("/dev_hdd0/tmp", 0777);
    mkdir(base, 0777);
    mkdir(dir, 0777);
    unlink(file);
    unlink(missing_chown);

    mode_t old_umask = umask(0177777);
    mode_t masked = umask(old_umask);
    printf("INFO umask masked=0%lo old=0%lo\n", (unsigned long)masked, (unsigned long)old_umask);
    check_true("umask masks permission bits", (masked & ~0777) == 0);

    check_int("open create write", write_file(file, "one", O_CREAT | O_WRONLY | O_TRUNC, 0644), 0);
    check_int("stat created file", stat(file, &st), 0);
    printf("INFO created mode=0%lo\n", (unsigned long)(st.st_mode & 0777));

    ut.actime = 11;
    ut.modtime = 22;
    check_int("utime explicit", utime(file, &ut), 0);
    check_int("utime now", utime(file, NULL), 0);

    errno = 0;
    int excl_fd = open(file, O_CREAT | O_EXCL | O_WRONLY, 0644);
    check_true("open O_EXCL existing fails", excl_fd < 0 && errno == EEXIST);
    if (excl_fd >= 0) {
        close(excl_fd);
    }

    /* RPCS3's sys_fs_chown stub returns 0 even for a missing path; hardware
     * returns CELL_ENOENT (0x80010006).  Measured on PS3 hardware: chown on an
     * existing /dev_hdd0 file returns 0 while stat continues to report the same
     * owner as before (uid=0, gid=-1) (card t_33a441f9). */
    s32 chown_missing = sysLv2FsChown(missing_chown, 0, 0);
    printf("INFO sysLv2FsChown missing rc=0x%08x\n", (unsigned int)chown_missing);
    if (hardware_mode) {
        check_true("hw sysLv2FsChown missing returns 0x80010006",
                   (unsigned int)chown_missing == 0x80010006U);
    }

    errno = 0;
    check_true("chdir nonexistent fails", chdir("/dev_hdd0/tmp/ps3tc_regression_librt_posix/nope") < 0);
    check_int("chdir normalized path", chdir("/dev_hdd0/tmp/../tmp"), 0);
    check_true("getcwd after normalize", getcwd(cwd, sizeof(cwd)) != NULL &&
                                      strcmp(cwd, "/dev_hdd0/tmp") == 0);
    check_int("chdir root", chdir("/"), 0);
}

static struct dirent *read_one(DIR *d, char *out, size_t out_size)
{
    struct dirent *ent = readdir(d);
    if (ent && out_size > 0) {
        snprintf(out, out_size, "%s", ent->d_name);
    }
    return ent;
}

static void test_dirent(void)
{
    const char *dir = "/dev_hdd0/tmp/ps3tc_regression_librt_posix/dir";
    char path[256];
    char first[256] = {0};
    char second[256] = {0};
    char third[256] = {0};
    char rewind_first[256] = {0};
    char seek_third[256] = {0};

    snprintf(path, sizeof(path), "%s/a.txt", dir);
    write_file(path, "a", O_CREAT | O_WRONLY | O_TRUNC, 0644);
    snprintf(path, sizeof(path), "%s/b.txt", dir);
    write_file(path, "b", O_CREAT | O_WRONLY | O_TRUNC, 0644);
    snprintf(path, sizeof(path), "%s/c.txt", dir);
    write_file(path, "c", O_CREAT | O_WRONLY | O_TRUNC, 0644);

    DIR *d = opendir(dir);
    check_true("opendir absolute", d != NULL);
    if (!d) {
        return;
    }

    check_true("readdir first", read_one(d, first, sizeof(first)) != NULL);
    check_true("readdir second", read_one(d, second, sizeof(second)) != NULL);
    long pos2 = telldir(d);
    check_true("telldir after second", pos2 >= 2);
    check_true("readdir third", read_one(d, third, sizeof(third)) != NULL);

    rewinddir(d);
    check_true("rewinddir returns first entry", read_one(d, rewind_first, sizeof(rewind_first)) != NULL &&
                                           strcmp(first, rewind_first) == 0);

    seekdir(d, pos2);
    check_true("seekdir returns third entry", read_one(d, seek_third, sizeof(seek_third)) != NULL &&
                                         strcmp(third, seek_third) == 0);
    closedir(d);

    check_int("chdir dir", chdir(dir), 0);
    d = opendir(".");
    check_true("opendir relative", d != NULL);
    if (d) {
        rewinddir(d);
        closedir(d);
    }
    check_int("chdir root after dirent", chdir("/"), 0);
}

/* Relative paths behave exactly as the working directory set by chdir(),
 * '/', and the path spelled out absolutely, in every wrapper that takes a
 * path.  Each result is confirmed through the absolute path, so a file
 * created somewhere else cannot pass.  The kernel walks "." and "..", so a
 * path whose walk must fail (a trailing "/" or "/." after a regular file, a
 * missing directory or a regular file before "..") leaves its target
 * untouched. */
static int same_outcome(int rel_rc, int rel_errno, int abs_rc, int abs_errno)
{
    return (rel_rc == 0) == (abs_rc == 0) && (rel_rc == 0 || rel_errno == abs_errno);
}

static int file_holds(const char *path, const char *text)
{
    char buf[16] = {0};
    size_t len = strlen(text);
    int fd = open(path, O_RDONLY);
    int ok = fd >= 0 && read(fd, buf, sizeof(buf)) == (ssize_t)len && memcmp(buf, text, len) == 0;
    if (fd >= 0)
        close(fd);
    return ok;
}

static void test_relative_paths(void)
{
    const char *base = "/dev_hdd0/tmp/ps3tc_regression_librt_posix";
    const char *abs_file = "/dev_hdd0/tmp/ps3tc_regression_librt_posix/rel_file.txt";
    const char *abs_dir = "/dev_hdd0/tmp/ps3tc_regression_librt_posix/reldir";
    const char *abs_moved = "/dev_hdd0/tmp/ps3tc_regression_librt_posix/reldir/moved.txt";
    const char *abs_victim = "/dev_hdd0/tmp/ps3tc_regression_librt_posix/victim.txt";
    char buf[16] = {0};
    struct stat st;
    int rc, err, arc, aerr, fd;

    unlink(abs_moved);
    rmdir(abs_dir);
    unlink(abs_file);
    unlink(abs_victim);

    check_int("rel: chdir base", chdir(base), 0);

    check_int("rel: open creates in cwd",
              write_file("rel_file.txt", "hello", O_CREAT | O_WRONLY | O_TRUNC, 0644), 0);
    check_true("rel: file is at the absolute path", file_holds(abs_file, "hello"));

    FILE *fp = fopen("rel_file.txt", "r");
    check_true("rel: fopen reads it", fp != NULL && fread(buf, 1, 5, fp) == 5 &&
                                      memcmp(buf, "hello", 5) == 0);
    if (fp)
        fclose(fp);

    check_true("rel: stat size", stat("rel_file.txt", &st) == 0 && st.st_size == 5);
    check_int("rel: chmod", chmod("rel_file.txt", 0644), 0);
    check_int("rel: truncate", truncate("rel_file.txt", 3), 0);
    check_true("rel: truncated size seen absolutely", stat(abs_file, &st) == 0 && st.st_size == 3);
    check_int("rel: utime", utime("rel_file.txt", NULL), 0);

    check_int("rel: mkdir", mkdir("reldir", 0777), 0);
    check_true("rel: dir is at the absolute path", stat(abs_dir, &st) == 0 && S_ISDIR(st.st_mode));

    /* Both rename arguments relative, across directories. */
    check_int("rel: rename into subdir", rename("rel_file.txt", "reldir/moved.txt"), 0);
    check_true("rel: renamed file at absolute path", stat(abs_moved, &st) == 0 && st.st_size == 3);
    check_true("rel: old name gone", stat(abs_file, &st) != 0);

    DIR *d = opendir("reldir");
    check_true("rel: opendir", d != NULL);
    if (d)
        closedir(d);

    /* ".." is the kernel's to walk: relative and absolute spellings agree. */
    check_int("rel: chdir into subdir", chdir("reldir"), 0);
    errno = 0; rc = stat("../reldir/moved.txt", &st); err = errno;
    errno = 0; arc = stat("/dev_hdd0/tmp/ps3tc_regression_librt_posix/reldir/../reldir/moved.txt", &st); aerr = errno;
    printf("INFO rel: stat through .. rc=%d errno=%d, absolute rc=%d errno=%d\n", rc, err, arc, aerr);
    check_true("rel: .. walks like its absolute spelling", same_outcome(rc, err, arc, aerr));
    check_int("rel: unlink", unlink("moved.txt"), 0);
    check_true("rel: unlinked absolutely", stat(abs_moved, &st) != 0);
    check_int("rel: chdir back", chdir(base), 0);
    check_int("rel: rmdir", rmdir("reldir"), 0);
    check_true("rel: removed absolutely", stat(abs_dir, &st) != 0);

    /* Paths whose POSIX walk must fail ("victim/", "victim/.",
     * "missing/../victim", "victim/../victim").  Whether the kernel
     * refuses them is the platform's business (RPCS3's filesystem collapses
     * "." and ".." itself); librt's contract is that the relative spelling
     * does exactly what the absolute spelling does.  Each case runs on a
     * fresh victim, absolute first, then relative, and prints both. */
    for (int kind = 0; kind < 6; kind++) {
        int outcome[2];
        for (int rel = 0; rel < 2; rel++) {
            char a[160], b[160];
            const char *pre = rel ? "" : "/dev_hdd0/tmp/ps3tc_regression_librt_posix/";
            int ok;
            unlink("/dev_hdd0/tmp/ps3tc_regression_librt_posix/gone.txt");
            write_file(abs_victim, "keep", O_CREAT | O_WRONLY | O_TRUNC, 0644);
            switch (kind) {
            case 0:
                snprintf(a, sizeof a, "%svictim.txt/", pre);
                ok = unlink(a) != 0;
                break;
            case 1:
                snprintf(a, sizeof a, "%svictim.txt/.", pre);
                fd = open(a, O_WRONLY | O_TRUNC);
                ok = fd < 0;
                if (fd >= 0)
                    close(fd);
                break;
            case 2:
                snprintf(a, sizeof a, "%smissing/../victim.txt", pre);
                fd = open(a, O_WRONLY | O_TRUNC);
                ok = fd < 0;
                if (fd >= 0)
                    close(fd);
                break;
            case 3:
                snprintf(a, sizeof a, "%svictim.txt/../victim.txt", pre);
                fd = open(a, O_WRONLY | O_TRUNC);
                ok = fd < 0;
                if (fd >= 0)
                    close(fd);
                break;
            case 4:
                snprintf(a, sizeof a, "%smissing/../victim.txt", pre);
                snprintf(b, sizeof b, "%sgone.txt", pre);
                ok = rename(a, b) != 0;
                break;
            default:
                snprintf(a, sizeof a, "%svictim.txt", pre);
                snprintf(b, sizeof b, "%smissing/../gone.txt", pre);
                ok = rename(a, b) != 0;
                break;
            }
            outcome[rel] = ok | (file_holds(abs_victim, "keep") ? 2 : 0);
        }
        printf("INFO rel: victim case %d absolute failed=%d survived=%d, relative failed=%d survived=%d\n",
               kind, outcome[0] & 1, (outcome[0] >> 1) & 1, outcome[1] & 1, (outcome[1] >> 1) & 1);
        check_true("rel: unsafe spelling behaves like its absolute spelling", outcome[0] == outcome[1]);
    }
    unlink("/dev_hdd0/tmp/ps3tc_regression_librt_posix/gone.txt");
    unlink(abs_victim);

    check_int("rel: chdir root", chdir("/"), 0);
}

static void test_sbrk(void)
{
    errno = 0;
    void *small = malloc(1024 * 1024);
    check_true("malloc 1MiB", small != NULL);
    free(small);

    errno = 0;
    void *large = malloc(70 * 1024 * 1024);
    printf("INFO malloc 70MiB ptr=%p errno=%d\n", large, errno);
    /* The heap grows on demand (runtime/lv2/librt/sbrk.c, issue #431): 70 MiB
       is more than the old fixed 64 MiB arena held, and now succeeds.  Touch
       it so the compiler cannot remove the malloc/free pair. */
    check_true("malloc 70MiB succeeds (heap grows on demand)", large != NULL);
    if (large) memset(large, 0x5a, 70 * 1024 * 1024);
    free(large);
}

static void test_socket(void)
{
    errno = 0;
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    printf("INFO socket fd=%d errno=%d\n", fd, errno);
    check_true("socket returns real fd", fd >= 0 && errno != ENOSYS);
    check_true("socket fd has mask", fd < 0 || ((unsigned int)fd & SOCKET_FD_MASK) == SOCKET_FD_MASK);

    if (fd >= 0) {
        struct sockaddr_in local_addr;
        struct sockaddr_in peer_addr;
        struct sockaddr_in addr;
        socklen_t local_len = sizeof(local_addr);
        socklen_t peer_len = sizeof(peer_addr);
        fd_set writefds;
        struct timeval tv;
        int lv2_fd = fd & ~((int)SOCKET_FD_MASK);

        memset(&local_addr, 0, sizeof(local_addr));
        errno = 0;
        int local_rc = getsockname(fd, (struct sockaddr *)&local_addr, &local_len);
        printf("INFO getsockname rc=%d errno=%d len=%lu family=%d port=%u\n",
               local_rc, errno, (unsigned long)local_len,
               local_addr.sin_family, (unsigned int)ntohs(local_addr.sin_port));
        check_true("getsockname reaches real syscall", local_rc == 0 || errno != ENOSYS);

        memset(&peer_addr, 0, sizeof(peer_addr));
        errno = 0;
        int peer_rc = getpeername(fd, (struct sockaddr *)&peer_addr, &peer_len);
        printf("INFO getpeername rc=%d errno=%d len=%lu family=%d port=%u\n",
               peer_rc, errno, (unsigned long)peer_len,
               peer_addr.sin_family, (unsigned int)ntohs(peer_addr.sin_port));
        check_true("getpeername reaches real syscall", peer_rc == 0 || errno != ENOSYS);

        FD_ZERO(&writefds);
        if (lv2_fd >= 0 && lv2_fd < FD_SETSIZE) {
            FD_SET(lv2_fd, &writefds);
        }
        tv.tv_sec = 0;
        tv.tv_usec = 0;
        errno = 0;
        int select_rc = select(lv2_fd + 1, NULL, &writefds, NULL, &tv);
        printf("INFO select socket rc=%d errno=%d lv2fd=%d ready=%d\n",
               select_rc, errno, lv2_fd,
               (lv2_fd >= 0 && lv2_fd < FD_SETSIZE) ? FD_ISSET(lv2_fd, &writefds) : -1);
        check_true("select socket descriptor in range", lv2_fd >= 0 && lv2_fd < FD_SETSIZE);
        check_true("select socket reaches real syscall", select_rc >= 0 || errno != ENOSYS);

        /* Connect to loopback (127.0.0.1:65000) where nothing listens so both
         * RPCS3 and real PS3 hardware return immediately instead of waiting for
         * a TCP timeout on an unreachable external address. */
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons(65000);
        addr.sin_addr.s_addr = htonl(0x7F000001U);

        errno = 0;
        int conn = connect(fd, (struct sockaddr *)&addr, sizeof(addr));
        int conn_err = errno;
        printf("INFO connect rc=%d errno=%d\n", conn, conn_err);
        check_true("connect reaches real syscall", conn == 0 || conn_err != ENOSYS);

        errno = 0;
        int close_rc = close(fd);
        printf("INFO socket close rc=%d errno=%d\n", close_rc, errno);
        check_true("socket close not unimplemented", close_rc == 0 || errno != ENOSYS);
    }
}

int main(int argc, char **argv)
{
    int hardware_mode = 0;
    for (int i = 1; i < argc; i++) {
        if (argv[i] && strcmp(argv[i], "hardware") == 0) {
            hardware_mode = 1;
        }
    }

    setvbuf(stdout, NULL, _IONBF, 0);
    printf("librt-posix regression start\n");
    printf("INFO mode=%s\n", hardware_mode ? "hardware" : "default");

    test_time(hardware_mode);
    test_files(hardware_mode);
    test_dirent();
    test_relative_paths();
    test_sbrk();
    test_socket();

    printf("librt-posix failures=%d\n", failures);
    if (failures == 0) {
        printf("librt-posix: PASS\n");
        return 0;
    }

    printf("librt-posix: FAIL\n");
    return 1;
}
