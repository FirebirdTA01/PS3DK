/* sample-dlfcn-loader - the same module as sample-module-loader, reached through dlfcn.h instead
 * of an import stub: dlopen loads and starts it, dlsym finds its exports by name, dlclose stops and
 * unloads it.  Built for ILP32 and for -mlp64.
 *
 * On the console the module is the real-signed sample_module_export.sprx beside the SELF (argv[0]'s
 * directory: ps3dk-run --file puts it there).  The .fake.sprx is only tried at /app_home, which is
 * where an RPCS3 run finds it: a console has loaded our real-signed modules, and the one run that
 * handed it a .fake.sprx hung it.  Prints DLFCN_OK, or DLFCN_FAIL with the first problems. */
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "module_export_contract.h"

static int failures;
#define EXPECT(cond, ...) do { if (!(cond)) { if (failures++ < 10) { printf("DLFCN_FAIL "); printf(__VA_ARGS__); printf("\n"); } } } while (0)

typedef int (*add_fn)(int, int);
typedef uint32_t (*counter_fn)(void);

int main(int argc, char **argv)
{
	printf("sample-dlfcn-loader: start (%s)\n", sizeof(void *) == 8 ? "LP64" : "ILP32");
	char path[512] = "";
	if (argc > 0 && argv[0] && strrchr(argv[0], '/')) {
		snprintf(path, sizeof path, "%s", argv[0]);
		strcpy(strrchr(path, '/') + 1, "sample_module_export.sprx");
	}
	void *h = path[0] ? dlopen(path, RTLD_NOW) : NULL;
	if (!h) {
		printf("sample-dlfcn-loader: %s: %s; trying /app_home\n", path[0] ? path : "(no argv[0])", dlerror());
		strcpy(path, "/app_home/sample_module_export.fake.sprx");
		h = dlopen(path, RTLD_NOW);
	}
	EXPECT(h != NULL, "dlopen %s: %s", path, h ? "" : dlerror());
	if (!h) { printf("DLFCN_FAIL %d\n", failures); return 1; }
	printf("sample-dlfcn-loader: opened %s\n", path);

	/* the same path again: the same handle, counted */
	void *h2 = dlopen(path, RTLD_LAZY);
	EXPECT(h2 == h, "second dlopen gave another handle");

	add_fn add = (add_fn)dlsym(h, "sample_calc_add");
	counter_fn counter = (counter_fn)dlsym(h, "sample_get_start_counter");
	EXPECT(add != NULL, "dlsym sample_calc_add: %s", add ? "" : dlerror());
	EXPECT(counter != NULL, "dlsym sample_get_start_counter: %s", counter ? "" : dlerror());
	if (add) EXPECT(add(2, 3) == 2 + 3 + 0x42, "sample_calc_add(2, 3) = %d", add(2, 3));
	if (counter) EXPECT(counter() == 1, "module_start ran %u times", (unsigned)counter());

	/* RTLD_DEFAULT and dlopen(NULL) search every open module */
	EXPECT(dlsym(RTLD_DEFAULT, "sample_calc_add") == (void *)add, "RTLD_DEFAULT lookup");
	void *all = dlopen(NULL, RTLD_NOW);
	EXPECT(all != NULL && dlsym(all, "sample_calc_add") == (void *)add, "dlopen(NULL) lookup");

	/* errors */
	(void)dlerror();   /* start the error checks from a clear state */
	EXPECT(dlsym(h, "sample_not_there") == NULL, "an unknown name was found");
	const char *e = dlerror();
	EXPECT(e && strstr(e, "not exported"), "dlerror after a missing symbol: %s", e ? e : "(none)");
	EXPECT(dlerror() == NULL, "dlerror does not clear");
	EXPECT(dlopen("/dev_hdd0/tmp/no-such-module.sprx", RTLD_NOW) == NULL && dlerror() != NULL, "dlopen of a missing file");

	/* closing: the count first, then the module */
	EXPECT(dlclose(h2) == 0, "dlclose (count 2 -> 1): %s", dlerror());
	EXPECT(dlsym(h, "sample_calc_add") != NULL, "the handle stays usable while counted");
	EXPECT(dlclose(h) == 0, "dlclose (unload): %s", dlerror());
	EXPECT(dlsym(h, "sample_calc_add") == NULL && dlerror() != NULL, "dlsym on a closed handle");
	EXPECT(dlclose(h) == -1, "a second dlclose succeeded");
	(void)dlerror();

	/* a fresh load starts the module again from its initial state */
	h = dlopen(path, RTLD_NOW);
	counter = h ? (counter_fn)dlsym(h, "sample_get_start_counter") : NULL;
	EXPECT(counter && counter() == 1, "reloaded module start count %u", counter ? (unsigned)counter() : 0u);
	if (h) EXPECT(dlclose(h) == 0, "final dlclose");

	printf(failures ? "DLFCN_FAIL %d\n" : "DLFCN_OK\n", failures);
	return failures != 0;
}
