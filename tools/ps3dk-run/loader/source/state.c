/*
 * ps3dk-loader: pairing key and persistent state, all under PRN_STATE_DIR, which no file-service root
 * contains.  The key is 32 random bytes generated on the host and imported once from a USB stick (out of band); it is
 * never printed, put in argv or served - only its fingerprint is shown.
 */
#include "loader.h"
#include "../../common/prn_sha256.h"
#include "../../common/ps3dk_run_proto.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/random_number.h>
#include <sys/stat.h>
#include <unistd.h>

/* A program that the loader starts may run without the loader's rights, and it must read its run key
 * (PRN_RUNKEY_FILE): others may pass through the folder, but not list it, and not read the pairing key. */
static void state_rights(void)
{
    mkdir(PRN_STATE_DIR, 0711);
    if (chmod(PRN_KEY_FILE, 0600) != 0 && errno != ENOENT) {
        loader_status("state: cannot protect the pairing key (errno %d); programs may not be able to start", errno);
        return;                                  /* keep the folder closed */
    }
    if (chmod(PRN_STATE_DIR, 0711) != 0) loader_status("state: cannot set the folder's rights (errno %d); programs may not be able to start", errno);
}

static char fp[24] = "(not paired)";

volatile int staged_on;

void loader_set_staged(int on, const char *who)
{
    staged_on = on;
    if (on) { FILE *f = fopen(PRN_STAGED_ON, "wb"); if (f) fclose(f); }
    else { unlink(PRN_STAGED_ON); loader_remove_tree(PRN_STAGE_KEEP); }
    loader_status("staged data %s (%s)", on ? "ON" : "OFF", who);
}

int loader_random(void *p, unsigned n)
{
    return sys_get_random_number(p, n) == 0 ? 0 : -1;
}

static void make_fingerprint(const uint8_t key[32])
{
    prn_sha256 s;
    uint8_t d[32];
    prn_sha256_init(&s);
    prn_sha256_update(&s, key, 32);
    prn_sha256_final(&s, d);
    for (int i = 0; i < 8; i++) snprintf(fp + 2 * i, 3, "%02x", d[i]);
}

int loader_key(uint8_t key[32])
{
    FILE *f = fopen(PRN_KEY_FILE, "rb");
    int ok;
    if (!f) { strcpy(fp, "(not paired)"); return -1; }
    ok = fread(key, 1, 32, f) == 32 && fgetc(f) == EOF;
    fclose(f);
    if (!ok) { strcpy(fp, "(bad key file)"); return -1; }
    make_fingerprint(key);
    return 0;
}

const char *loader_fingerprint(void) { return fp; }

/* PRN_KEY_FILE ".new": only its owner may read it before a byte of the key is in it.  0, or -1 and no file. */
static int write_key(const uint8_t key[32])
{
    int fd, ok;
    unlink(PRN_KEY_FILE ".new");
    fd = open(PRN_KEY_FILE ".new", O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) return -1;
    ok = chmod(PRN_KEY_FILE ".new", 0600) == 0 && write(fd, key, 32) == 32;
    if (close(fd) != 0) ok = 0;
    if (!ok) unlink(PRN_KEY_FILE ".new");
    return ok ? 0 : -1;
}

/* An import that stopped half way leaves the old key in ".old" and none in its place: puts it back.  0 when there is
 * nothing to do or it worked; -1 leaves every file as it is. */
static int recover_key(void)
{
    struct stat st;
    if (stat(PRN_KEY_FILE, &st) == 0) return 0;
    if (errno == ENOENT) {
        if (stat(PRN_KEY_FILE ".old", &st) != 0) { if (errno == ENOENT) return 0; }
        else if (rename(PRN_KEY_FILE ".old", PRN_KEY_FILE) == 0) return 0;
    }
    loader_status("state: cannot put the previous pairing key back (errno %d); it may still be in state/key.old", errno);
    return -1;
}

/* ".new" becomes the key.  The rename does not replace a file, so the old key steps aside; -1: the old key is back, or
 * still in ".old" for recover_key(). */
static int store_key(void)
{
    struct stat st;
    const int had = stat(PRN_KEY_FILE, &st) == 0;
    if (had) unlink(PRN_KEY_FILE ".old");        /* a key is in place, so this is not the only copy */
    if (had && rename(PRN_KEY_FILE, PRN_KEY_FILE ".old") != 0) {
        unlink(PRN_KEY_FILE ".new");
        loader_status("key import: cannot store key");
        return -1;
    }
    if (rename(PRN_KEY_FILE ".new", PRN_KEY_FILE) != 0) {
        unlink(PRN_KEY_FILE ".new");
        if (recover_key() == 0) loader_status("key import: cannot store key");
        return -1;
    }
    if (had) unlink(PRN_KEY_FILE ".old");
    return 0;
}

int loader_import_key(void)
{
    static const char *const src[] = { "/dev_usb000/PS3DKRUN.KEY", "/dev_usb001/PS3DKRUN.KEY" };
    uint8_t key[32];
    for (unsigned i = 0; i < sizeof src / sizeof src[0]; i++) {
        FILE *f = fopen(src[i], "rb");
        int ok;
        if (!f) continue;
        ok = fread(key, 1, 32, f) == 32 && fgetc(f) == EOF;
        fclose(f);
        if (!ok) { loader_status("key import: %s is not exactly 32 bytes", src[i]); return -1; }
        if (recover_key() != 0) { memset(key, 0, sizeof key); return -1; }
        state_rights();
        if (write_key(key) != 0) { memset(key, 0, sizeof key); loader_status("key import: cannot write state"); return -1; }
        if (store_key() != 0) { memset(key, 0, sizeof key); return -1; }
        make_fingerprint(key);
        memset(key, 0, sizeof key);
        loader_status("key imported from %s - fingerprint %s (remove the file from the stick)", src[i], fp);
        return 0;
    }
    loader_status("key import: no PS3DKRUN.KEY on /dev_usb000 or /dev_usb001");
    return -1;
}

void loader_revoke_key(void)
{
    unlink(PRN_KEY_FILE);
    unlink(PRN_KEY_FILE ".old");
    unlink(PRN_KEY_FILE ".new");
    unlink(PRN_RUNKEY_FILE);
    strcpy(fp, "(not paired)");
    loader_status("key revoked: every session is rejected until a key is imported again");
}

void loader_state_init(int returning)
{
    struct stat st;
    recover_key();
    state_rights();
    if (returning && stat(PRN_STAGED_ON, &st) == 0) {
        staged_on = 1;   /* quietly: the run's data is moved to the keep directory by loader_clean_runs */
    } else {
        loader_set_staged(0, returning ? "was off before the run" : "cold start");
    }
    if (returning && stat(PRN_FILES_ON, &st) == 0) {
        loader_set_files(1, "restored after the run");
    } else {
        unlink(PRN_FILES_ON);
        loader_set_files(0, returning ? "was off before the run" : "cold start");
    }
}
