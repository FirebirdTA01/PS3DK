/*
 * Loads the static_objects module and checks that its static objects are
 * constructed before module_start and destroyed after module_stop.
 *
 * The module is looked for in the directory argv[1] names, in the directory
 * of argv[0], in /dev_hdd0/tmp/ps3dk-static-objects and in /app_home, as
 * .sprx first, then .fake.sprx, then .prx.
 */
#include <stdio.h>
#include <string.h>
#include <sys/process.h>
#include <sys/prx.h>

#include "static_objects.h"

SYS_PROCESS_PARAM(1001, 0x10000);

static int failures;

static void check(const char *what, long got, long want)
{
	printf("STATOBJ %s %s got=%ld want=%ld\n", got == want ? "PASS" : "FAIL", what, got, want);
	failures += got != want;
}

static sys_prx_id_t load(int argc, char **argv)
{
	static const char *const ext[] = { ".sprx", ".fake.sprx", ".prx" };
	char dirs[4][160] = { "", "", "/dev_hdd0/tmp/ps3dk-static-objects", "/app_home" };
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
			printf("STATOBJ try %s rc=0x%08lx\n", path, (unsigned long)(uint32_t)id);
			if (id >= 0)
				return id;
		}
	}
	return id;
}

/* Loads the module, stops and unloads it.  With REFUSE the module first refuses
 * a stop; then it has to go on with its objects as they are. */
static void run(int argc, char **argv, int refuse)
{
	static event_log log;
	const uint32_t want[] = { MODULE_START, refuse ? STOP_REFUSED : 0, MODULE_STOP, AT_EXIT,
	                          SECOND_DESTROYED, FIRST_DESTROYED };
	uint32_t argument = (uint32_t)(uintptr_t)&log, events = 0;
	int modres = -1;

	memset(&log, 0, sizeof(log));
	printf("STATOBJ round: %s\n", refuse ? "stop refused, then accepted" : "stop accepted");
	sys_prx_id_t id = load(argc, argv);
	check("load", id >= 0, 1);
	if (id < 0)
		return;
	check("start", sys_prx_start_module(id, sizeof(argument), &argument, &modres, 0, NULL), 0);
	check("start result", modres, SYS_PRX_RESIDENT);
	if (failures)
		return;

	check("objects before module_start", (long)obj_constructed(), 2);
	check("values from the constructors", (long)obj_value(), 3 * 100 + 5 * 2);

	if (refuse) {
		uint32_t stop = REFUSE_STOP;
		check("refused stop", sys_prx_stop_module(id, sizeof(stop), &stop, &modres, 0, NULL), 0);
		check("refused stop result", modres, SYS_PRX_STOP_FAIL);
		check("events after it", (long)log.events, 2);
		check("values after it", (long)obj_value(), 3 * 100 + 5 * 2);
	}
	int rc = sys_prx_stop_module(id, 0, NULL, &modres, 0, NULL);
	if (refuse && (unsigned)rc == 0x8001113f) {
		/* RPCS3 does not stop a module again that has refused; the PS3 does. */
		printf("STATOBJ SKIP second stop rc=0x%08x\n", (unsigned)rc);
		return;
	}
	check("stop", rc, 0);
	check("unload", sys_prx_unload_module(id, 0, NULL) >= 0, 1);

	for (int i = 0; i < 6; i++)
		if (want[i])
			check("order of the events", (long)log.event[events++], (long)want[i]);
	check("events", (long)log.events, (long)events);
}

int main(int argc, char **argv)
{
	run(argc, argv, 0);
	if (!failures)
		run(argc, argv, 1);
	printf(failures ? "STATOBJ_RESULT FAIL %d\n" : "STATOBJ_ALL_PASS\n", failures);
	return failures != 0;
}
