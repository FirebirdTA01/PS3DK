/* The pairing key and the rights of the loader's state folder: tools/ps3dk-run/loader/source/state.c, compiled here
 * with its paths in the current directory and with one file call at a time made to fail. */
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../../tools/ps3dk-run/common/ps3dk_run_proto.h"
#undef PRN_STATE_DIR
#define PRN_STATE_DIR "state"

static const char *broken = "";         /* the call that fails */
static int opened_mode = -1, mode_at_write = -1, failures, said;
static int fails(const char *call) { if (strcmp(broken, call)) return 0; errno = EIO; return 1; }
static int mode_of(const char *p) { struct stat st; return stat(p, &st) ? -1 : (int)(st.st_mode & 0777); }
static int t_open(const char *p, int flags, int mode)
{
	if (fails("open")) return -1;
	const int fd = open(p, flags, mode);
	opened_mode = mode_of(p);
	return fd;
}
static ssize_t t_write(int fd, const void *b, size_t n)
{
	mode_at_write = mode_of(PRN_KEY_FILE ".new");
	if (fails("write")) return -1;
	return write(fd, b, strcmp(broken, "short write") ? n : n - 1);
}
static int t_close(int fd) { const int rc = close(fd); return fails("close") ? -1 : rc; }
static int t_chmod(const char *p, mode_t m)
{
	if (!strcmp(p, PRN_KEY_FILE ".new") && fails("chmod new")) return -1;
	if (!strcmp(p, PRN_KEY_FILE) && fails("chmod key")) return -1;
	return chmod(p, m);
}
static int t_rename(const char *a, const char *b)
{
	if (!strcmp(a, PRN_KEY_FILE ".new") && fails("rename")) return -1;
	if (!strcmp(a, PRN_KEY_FILE) && fails("rename aside")) return -1;
	if (!strcmp(b, PRN_KEY_FILE) && fails("rename to key")) return -1;      /* also when the old key is put back */
	return rename(a, b);
}
static FILE *t_fopen(const char *p, const char *how) { return fopen(strncmp(p, "/dev_usb000/", 12) ? p : "stick", how); }
#define open t_open
#define write t_write
#define close t_close
#define chmod t_chmod
#define fopen t_fopen
#define rename t_rename
#include "../../tools/ps3dk-run/loader/source/state.c"
#undef open
#undef write
#undef close
#undef chmod
#undef fopen
#undef rename

void loader_status(const char *fmt, ...) { said += strstr(fmt, "cannot put the previous") != NULL; }
void loader_remove_tree(const char *dir) { (void)dir; }
void loader_set_files(int on, const char *who) { (void)on; (void)who; }
int sys_get_random_number(void *p, uint64_t n) { memset(p, 0, n); return 0; }

#define CHECK(x) do { if (!(x)) { failures++; printf("FAIL line %d (%s): %s\n", __LINE__, broken, #x); } } while (0)
static void put(const char *p, int byte, int n) { FILE *f = fopen(p, "wb"); if (!f) exit(2); while (n--) fputc(byte, f); fclose(f); }
static int key_is(int byte)
{
	uint8_t k[32];
	if (loader_key(k)) return 0;
	for (int i = 0; i < 32; i++) if (k[i] != byte) return 0;
	return 1;
}

int main(void)
{
	umask(022);
	/* a first start, and an import */
	loader_state_init(0);
	CHECK(mode_of(PRN_STATE_DIR) == 0711);
	put("stick", 'a', 32);
	CHECK(loader_import_key() == 0 && key_is('a'));
	CHECK(opened_mode == 0600 && mode_at_write == 0600 && mode_of(PRN_KEY_FILE) == 0600);
	/* a leftover that everybody may read does not receive the key */
	put(PRN_KEY_FILE ".new", 'x', 5);
	chmod(PRN_KEY_FILE ".new", 0666);
	put("stick", 'b', 32);
	CHECK(loader_import_key() == 0 && key_is('b') && mode_at_write == 0600);
	/* the rights of an older loader are repaired at the start */
	chmod(PRN_KEY_FILE, 0644); chmod(PRN_STATE_DIR, 0700);
	loader_state_init(1);
	CHECK(mode_of(PRN_STATE_DIR) == 0711 && mode_of(PRN_KEY_FILE) == 0600);
	/* a key that cannot be protected keeps the folder closed */
	chmod(PRN_KEY_FILE, 0644); chmod(PRN_STATE_DIR, 0700); broken = "chmod key";
	loader_state_init(1);
	CHECK(mode_of(PRN_STATE_DIR) == 0700);
	broken = "";
	loader_state_init(1);
	/* a failed import says so, leaves no file and keeps the old key */
	static const char *const faults[] = { "open", "chmod new", "write", "short write", "close", "rename", "rename aside" };
	put("stick", 'c', 32);
	for (int i = 0; i < 7; i++) {
		broken = faults[i]; mode_at_write = -1;
		CHECK(loader_import_key() == -1);
		CHECK(mode_of(PRN_KEY_FILE ".new") == -1 && mode_of(PRN_KEY_FILE ".old") == -1 && key_is('b') && mode_of(PRN_KEY_FILE) == 0600);
		CHECK(strcmp(broken, "chmod new") || mode_at_write == -1);      /* not a byte written */
	}
	broken = "";
	put("stick", 'd', 33);
	CHECK(loader_import_key() == -1 && key_is('b'));
	/* the old key cannot be put back either: it survives every further try, and comes back at the next start */
	broken = "rename to key";
	put("stick", 'c', 32);
	for (int i = 0; i < 3; i++) {
		said = 0;
		CHECK(loader_import_key() == -1 && said);
		CHECK(mode_of(PRN_KEY_FILE) == -1 && mode_of(PRN_KEY_FILE ".old") == 0600 && mode_of(PRN_KEY_FILE ".new") == -1);
	}
	loader_state_init(1);
	CHECK(mode_of(PRN_KEY_FILE ".old") == 0600);
	broken = "";
	loader_state_init(1);
	CHECK(key_is('b') && mode_of(PRN_KEY_FILE) == 0600 && mode_of(PRN_KEY_FILE ".old") == -1);
	/* or at the next import */
	rename(PRN_KEY_FILE, PRN_KEY_FILE ".old");
	broken = "write";
	CHECK(loader_import_key() == -1 && key_is('b'));
	broken = "";
	/* a revoked key leaves no copy */
	put(PRN_KEY_FILE ".old", 'b', 32);
	loader_revoke_key();
	CHECK(mode_of(PRN_KEY_FILE) == -1 && mode_of(PRN_KEY_FILE ".old") == -1);
	put("stick", 'e', 32);
	CHECK(loader_import_key() == 0 && key_is('e') && mode_of(PRN_KEY_FILE ".old") == -1);
	printf("loader state: %s\n", failures ? "FAIL" : "all checks passed");
	return failures != 0;
}
