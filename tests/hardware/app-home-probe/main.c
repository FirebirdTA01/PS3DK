/* app-home-probe: reads its data the ways games do, with the data served from the host by
 * `ps3dk-run <console> app-home-probe.self --app-home <dir>` (make <dir> with make-data.py).
 * Checks: cellGameBootCheck + cellGameContentPermit report /app_home; cellFs open/read/lseek/fstat/stat;
 * fopen/fseek/fread/fstat; opendir/readdir and cellFsOpendir/Readdir; a missing file and a write open are
 * refused; every byte equals the pattern make-data.py wrote.  Prints APPHOME_OK or APPHOME_FAIL <n>.
 * With --stage the same data is on disk (runs/<id>/app_home): the content path is that directory, /app_home
 * paths are rewritten onto it, and writes are not refused (the write checks are skipped). */
#include <cell/fs/cell_fs_file_api.h>
#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/process.h>
#include <sys/stat.h>
#include <cell/sysmodule.h>
#include <cell/sysutil_gamecontent.h>

SYS_PROCESS_PARAM(1001, 0x100000);

static int failures;
#define EXPECT(cond, ...)                                                                                              \
	do {                                                                                                               \
		if (!(cond)) {                                                                                                 \
			++failures;                                                                                                \
			printf("APPHOME FAIL ");                                                                                   \
			printf(__VA_ARGS__);                                                                                       \
			printf("\n");                                                                                              \
		}                                                                                                              \
	} while (0)

/* make-data.py: byte i of a file named N is (i * 7 + N's length) & 0xff */
static int pattern_ok(const uint8_t *b, uint64_t off, uint64_t n, size_t name_len)
{
	for (uint64_t i = 0; i < n; i++)
		if (b[i] != (uint8_t)((off + i) * 7 + name_len)) return 0;
	return 1;
}

int main(void)
{
	printf("APPHOME start\n");
	/* the game utility: the content paths come from the boot check */
	cellSysmoduleLoadModule(CELL_SYSMODULE_SYSUTIL_GAME);
	unsigned int type = 0, attr = 0;
	CellGameContentSize size;
	char dir_name[CELL_GAME_DIRNAME_SIZE];
	int r = cellGameBootCheck(&type, &attr, &size, dir_name);
	printf("APPHOME bootcheck %d type %u dir %s\n", r, type, r == 0 ? dir_name : "-");
	char content[CELL_GAME_PATH_MAX] = "", usrdir[CELL_GAME_PATH_MAX] = "";
	r = cellGameContentPermit(content, usrdir);
	printf("APPHOME permit %d content %s usrdir %s\n", r, content, usrdir);
	/* host-served: /app_home; staged (--stage): the run's own copy, .../runs/<id>/app_home, writable on disk */
	size_t ul = strlen(usrdir);
	int staged = strcmp(usrdir, "/app_home") != 0 && strstr(usrdir, "/runs/") && ul > 9 && !strcmp(usrdir + ul - 9, "/app_home");
	puts(staged ? "APPHOME mode staged" : "APPHOME mode host-served");
	EXPECT(r == 0 && (staged || strcmp(usrdir, "/app_home") == 0), "ContentPermit usrdir is /app_home or a staged copy (%s)", usrdir);

	/* cellFs: a 3 MiB file read in uneven pieces (several host replies), with seeks and fstat */
	static uint8_t buf[3u << 20];
	char path[256];
	snprintf(path, sizeof path, "%s/Data/big.bin", usrdir);
	int fd = -1;
	CellFsErrno e = cellFsOpen(path, CELL_FS_O_RDONLY, &fd, NULL, 0);
	EXPECT(e == CELL_FS_SUCCEEDED, "cellFsOpen %s -> 0x%x", path, (unsigned)e);
	if (e == CELL_FS_SUCCEEDED) {
		CellFsStat sb;
		EXPECT(cellFsFstat(fd, &sb) == CELL_FS_SUCCEEDED && sb.st_size == (3u << 20), "fstat size %llu",
		       (unsigned long long)sb.st_size);
		uint64_t got = 0, n = 0;
		while (got < sizeof buf && cellFsRead(fd, buf + got, 700001, &n) == CELL_FS_SUCCEEDED && n) got += n;
		EXPECT(got == sizeof buf && pattern_ok(buf, 0, got, 7), "cellFsRead whole file: %llu bytes", (unsigned long long)got);
		uint64_t pos = 0;
		EXPECT(cellFsLseek(fd, 1234567, CELL_FS_SEEK_SET, &pos) == CELL_FS_SUCCEEDED && pos == 1234567, "lseek");
		EXPECT(cellFsRead(fd, buf, 4096, &n) == CELL_FS_SUCCEEDED && n == 4096 && pattern_ok(buf, 1234567, 4096, 7),
		       "read after lseek");
		EXPECT(cellFsLseek(fd, -10, CELL_FS_SEEK_END, &pos) == CELL_FS_SUCCEEDED && pos == (3u << 20) - 10, "lseek end");
		EXPECT(cellFsRead(fd, buf, 100, &n) == CELL_FS_SUCCEEDED && n == 10, "short read at the end (%llu)",
		       (unsigned long long)n);
		EXPECT(cellFsClose(fd) == CELL_FS_SUCCEEDED, "cellFsClose");
	}
	CellFsStat sb;
	snprintf(path, sizeof path, "%s/Mossbrook.ini", usrdir);
	EXPECT(cellFsStat(path, &sb) == CELL_FS_SUCCEEDED && sb.st_size == 4096 && (sb.st_mode & CELL_FS_S_IFREG),
	       "cellFsStat ini");
	snprintf(path, sizeof path, "%s/Data/none.bin", usrdir);
	EXPECT(cellFsOpen(path, CELL_FS_O_RDONLY, &fd, NULL, 0) == CELL_FS_ENOENT, "missing file is ENOENT");
	snprintf(path, sizeof path, "%s/Data/new.bin", usrdir);
	if (!staged)
		EXPECT(cellFsOpen(path, CELL_FS_O_WRONLY | CELL_FS_O_CREAT, &fd, NULL, 0) == CELL_FS_EROFS, "write open is EROFS");

	/* stdio through librt */
	FILE *f = fopen("/app_home/Mossbrook.ini", "rb");
	EXPECT(f != NULL, "fopen ini (errno %d)", errno);
	if (f) {
		size_t n = fread(buf, 1, 8192, f);
		EXPECT(n == 4096 && pattern_ok(buf, 0, n, 13), "fread ini %zu", n);
		EXPECT(fseek(f, 100, SEEK_SET) == 0 && fread(buf, 1, 10, f) == 10 && pattern_ok(buf, 100, 10, 13), "fseek+fread");
		struct stat st;
		EXPECT(fstat(fileno(f), &st) == 0 && st.st_size == 4096, "fstat via librt");
		fclose(f);
	}
	struct stat st;
	EXPECT(stat("/app_home/Data", &st) == 0 && S_ISDIR(st.st_mode), "stat directory");
	errno = 0;
	EXPECT(fopen("/app_home/nothing.txt", "rb") == NULL && errno == ENOENT, "fopen missing: errno %d", errno);
	errno = 0;
	if (!staged)
		EXPECT(fopen("/app_home/out.txt", "wb") == NULL && errno == EROFS, "fopen for writing: errno %d", errno);

	/* directories, both ways */
	DIR *d = opendir("/app_home/Data");
	EXPECT(d != NULL, "opendir");
	int seen_big = 0, seen_sub = 0, entries = 0;
	struct dirent *ent;
	while (d && (ent = readdir(d)) != NULL) {
		if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, "..")) continue;   /* lv2 lists them on disk */
		entries++;
		if (strcmp(ent->d_name, "big.bin") == 0 && ent->d_type == DT_REG) seen_big = 1;
		if (strcmp(ent->d_name, "sub") == 0 && ent->d_type == DT_DIR) seen_sub = 1;
	}
	if (d) closedir(d);
	EXPECT(entries == 2 && seen_big && seen_sub, "readdir: %d entries", entries);
	fd = -1;
	EXPECT(cellFsOpendir("/app_home", &fd) == CELL_FS_SUCCEEDED, "cellFsOpendir");
	if (fd >= 0) {
		CellFsDirent de;
		uint64_t n = 0;
		int count = 0;
		while (cellFsReaddir(fd, &de, &n) == CELL_FS_SUCCEEDED && n)
			if (strcmp(de.d_name, ".") && strcmp(de.d_name, "..")) count++;
		EXPECT(count == 2, "cellFsReaddir: %d entries (Data, Mossbrook.ini)", count);
		cellFsClosedir(fd);
	}

	/* the console's own disk still works next to it */
	f = fopen("/dev_hdd0/tmp/app-home-probe.txt", "wb");
	EXPECT(f != NULL, "a normal path still opens for writing");
	if (f) { fputs("ok\n", f); fclose(f); }

	printf(failures ? "APPHOME_FAIL %d\n" : "APPHOME_OK\n", failures);
	return failures ? 1 : 0;
}
