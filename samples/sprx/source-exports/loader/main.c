/*
 * Loads the source_exports module, calls its functions through the import
 * archives made from the built module, and reads and writes its variable.
 *
 * The module is looked for in the directory argv[1] names, in the directory
 * of argv[0], in /dev_hdd0/tmp/ps3dk-source-exports and in /app_home, as
 * .sprx first, then .fake.sprx, then .prx.
 */
#include <stdio.h>
#include <string.h>
#include <sys/process.h>
#include <sys/prx.h>

#include "source_exports.h"

SYS_PROCESS_PARAM(1001, 0x10000);

static int failures;

static void check(const char *what, long got, long want)
{
	printf("SRCEXP %s %s got=%ld want=%ld\n", got == want ? "PASS" : "FAIL", what, got, want);
	failures += got != want;
}

static sys_prx_id_t load(int argc, char **argv)
{
	static const char *const ext[] = { ".sprx", ".fake.sprx", ".prx" };
	char dirs[4][160] = { "", "", "/dev_hdd0/tmp/ps3dk-source-exports", "/app_home" };
	sys_prx_id_t id = -1;

	if (argc > 1 && argv[1] != NULL && argv[1][0] == '/')
		snprintf(dirs[0], sizeof(dirs[0]), "%s", argv[1]);
	if (argc > 0 && argv[0] != NULL && argv[0][0] == '/') {
		snprintf(dirs[1], sizeof(dirs[1]), "%s", argv[0]);
		*strrchr(dirs[1], '/') = '\0';
	}
	for (int d = 0; d < 4; d++) {
		if (dirs[d][0] == '\0')
			continue;
		for (int e = 0; e < 3; e++) {
			char path[200];
			snprintf(path, sizeof(path), "%s/%s%s", dirs[d], MODULE_STEM, ext[e]);
			id = sys_prx_load_module(path, 0, NULL);
			printf("SRCEXP try %s rc=0x%08lx\n", path, (unsigned long)(uint32_t)id);
			if (id >= 0)
				return id;
		}
	}
	return id;
}

int main(int argc, char **argv)
{
	int modres = -1;
	sys_prx_id_t id = load(argc, argv);

	check("load", id >= 0, 1);
	if (id < 0)
		goto done;
	check("start", sys_prx_start_module(id, 0, NULL, &modres, 0, NULL), 0);
	check("start result", modres, SYS_PRX_RESIDENT);
	if (failures)
		goto done;

	check("src_add", src_add(40, 2), 42);
	check("src_scale", src_scale(5), 15);
	check("src_factor read", src_factor, 3);
	src_factor = 7;
	check("src_scale after a write", src_scale(5), 35);
	check("src_count first", (long)src_count(), 1);
	check("src_count second", (long)src_count(), 2);

	check("stop", sys_prx_stop_module(id, 0, NULL, &modres, 0, NULL), 0);
	check("unload", sys_prx_unload_module(id, 0, NULL) >= 0, 1);
done:
	printf(failures ? "SRCEXP_RESULT FAIL %d\n" : "SRCEXP_ALL_PASS\n", failures);
	return failures != 0;
}
