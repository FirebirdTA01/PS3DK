/* hello-ppu-shm - System V IPC on lv2 (sys/ipc.h, sys/shm.h).
 *
 * lv2 has no System V IPC: shmget, shmat, shmdt and shmctl fail with ENOSYS (shmat returns
 * (void *)-1), so ported code can detect it and fall back.  ftok works: the same path and id give
 * the same key, another id or path another key, and a missing file fails with ENOENT.
 * Prints SHM_OK, or SHM_FAIL with the first problems. */
#include <errno.h>
#include <stdio.h>
#include <sys/ipc.h>
#include <sys/shm.h>

static int failures;
#define EXPECT(cond, ...) do { if (!(cond)) { if (failures++ < 8) { printf("SHM_FAIL "); printf(__VA_ARGS__); printf("\n"); } } } while (0)

int main(void)
{
	printf("hello-ppu-shm: start\n");
	const char *a = "/dev_hdd0/tmp/hello-ppu-shm-a.key", *b = "/dev_hdd0/tmp/hello-ppu-shm-b.key";
	FILE *f = fopen(a, "w");
	if (f) { fputs("a\n", f); fclose(f); }
	f = fopen(b, "w");
	if (f) { fputs("b\n", f); fclose(f); }

	const key_t k1 = ftok(a, 'S'), k2 = ftok(a, 'S'), k3 = ftok(a, 'T'), k4 = ftok(b, 'S');
	printf("hello-ppu-shm: ftok a/S %#lx, a/T %#lx, b/S %#lx\n", (unsigned long)k1, (unsigned long)k3, (unsigned long)k4);
	EXPECT(k1 != (key_t)-1 && k1 != IPC_PRIVATE, "ftok: errno %d", errno);
	EXPECT(k1 == k2, "ftok is not stable (%#lx, %#lx)", (unsigned long)k1, (unsigned long)k2);
	EXPECT(k1 != k3, "ftok ignores the id");
	EXPECT(k1 != k4, "ftok ignores the path");
	errno = 0;
	EXPECT(ftok("/dev_hdd0/tmp/hello-ppu-shm-none.key", 'S') == (key_t)-1 && errno == ENOENT, "ftok of a missing file: errno %d", errno);

	errno = 0;
	EXPECT(shmget(k1, 65536, IPC_CREAT | 0600) == -1 && errno == ENOSYS, "shmget: errno %d", errno);
	errno = 0;
	EXPECT(shmat(0, NULL, 0) == (void *)-1 && errno == ENOSYS, "shmat: errno %d", errno);
	errno = 0;
	EXPECT(shmdt((void *)0x10000) == -1 && errno == ENOSYS, "shmdt: errno %d", errno);
	struct shmid_ds ds;
	errno = 0;
	EXPECT(shmctl(0, IPC_STAT, &ds) == -1 && errno == ENOSYS, "shmctl: errno %d", errno);

	remove(a);
	remove(b);
	printf(failures ? "SHM_FAIL %d\n" : "SHM_OK\n", failures);
	return failures != 0;
}
