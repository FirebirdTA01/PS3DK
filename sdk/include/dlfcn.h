/* dlfcn.h - dynamic loading over lv2 PRX modules (librt, runtime/lv2/librt/dlfcn.c).
 *
 *   dlopen    loads a PRX (.sprx) with sys_prx_load_module and starts it; the same path opened again
 *             returns the same handle with its count raised.  dlopen(NULL) returns a handle that searches
 *             every open module, as RTLD_DEFAULT does.
 *   dlsym     finds a symbol among the module's exports by its NID, the hash of the name that stub
 *             libraries use (SHA-1 of the name and the platform suffix).  So it finds every export
 *             whose NID is the hash of its name, which is how exports are normally named; an export
 *             given an arbitrary NID is not found by name.  RTLD_DEFAULT searches every open handle.
 *             A function comes back as the module's own descriptor, callable through a function
 *             pointer of the right type in both ABIs (ILP32 and -mlp64 both use 8-byte descriptors).
 *   dlclose   stops and unloads the module when its count reaches zero.
 *   dlerror   the last error of the calling thread, once, then NULL.
 * The RTLD_* mode flags are accepted; binding is always immediate and symbols always local.
 * The main program has no export table, so its own symbols are not found.
 * See docs/sdk/posix-dlfcn.md. */
#ifndef __PS3DK_DLFCN_H__
#define __PS3DK_DLFCN_H__

#ifdef __SPU__
#error "dlfcn.h is PPU-only"
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define RTLD_LAZY   0x0001
#define RTLD_NOW    0x0002
#define RTLD_GLOBAL 0x0100
#define RTLD_LOCAL  0x0000

#define RTLD_DEFAULT ((void *)0)

void *dlopen(const char *file, int mode);
void *dlsym(void *handle, const char *name);
int dlclose(void *handle);
char *dlerror(void);

#ifdef __cplusplus
}
#endif

#endif
