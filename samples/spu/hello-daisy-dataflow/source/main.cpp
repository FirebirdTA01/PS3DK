/* hello-daisy-dataflow: a picture goes through two SPUs of unequal speed.
 *
 *   1. ordered: one SPU reads the picture tile by tile (StrideRemote) into a
 *      ScatterPipe, two SPUs work, one SPU collects the tiles from a
 *      GatherPipe.  The tiles must arrive in their old order.
 *   2. shared: three SPUs take tiles from the picture and put each into its
 *      old place in a second picture (shared memory reader and writer).
 *
 * Prints HELLO_DAISY_DATAFLOW <check> PASS/FAIL and a last line. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/process.h>
#include <sys/spu_image.h>
#include <sys/spu_initialize.h>
#include <sys/spu_thread.h>
#include <sys/spu_thread_group.h>

#include "dataflow.h"
#include "spu_dataflow_bin.h"

SYS_PROCESS_PARAM(1001, 0x10000);

static Shared shared;

static int run(const Role *roles, int count)
{
	sys_spu_image_t img;
	sys_spu_thread_group_t group;
	sys_spu_thread_t thread;
	int cause, status = -1;
	int rc = sys_spu_image_import(&img, spu_dataflow_bin, SYS_SPU_IMAGE_PROTECT);
	if (rc != CELL_OK)
		return rc;
	sys_spu_thread_group_attribute_t ga = { .nsize = 9, .name = "dataflow", .type = 0 };
	sys_spu_thread_attribute_t ta = { .name = "dataflow", .nsize = 9, .option = SPU_THREAD_ATTR_NONE };
	rc = sys_spu_thread_group_create(&group, count, 100, &ga);
	for (int i = 0; rc == CELL_OK && i < count; i++) {
		sys_spu_thread_argument_t arg = { (uint64_t)(uintptr_t)&shared, (uint64_t)roles[i], (uint64_t)i, 0 };
		rc = sys_spu_thread_initialize(&thread, group, i, &img, &ta, &arg);
	}
	if (rc == CELL_OK)
		rc = sys_spu_thread_group_start(group);
	if (rc == CELL_OK)
		rc = sys_spu_thread_group_join(group, &cause, &status);
	sys_spu_thread_group_destroy(group);
	sys_spu_image_close(&img);
	return rc;
}

static uint32_t pixel_of_tile(uint32_t tile, uint32_t y, uint32_t x)
{
	return work(shared.in[tile / TILES_X * TILE + y][tile % TILES_X * TILE + x]);
}

static bool report(const char *what, int rc, uint32_t wrong, int first, int last)
{
	uint32_t tiles = 0;
	printf("%s: rc %d, wrong pixels %u, tiles per SPU", what, rc, (unsigned)wrong);
	for (int i = first; i <= last; i++) {
		printf(" %u", (unsigned)shared.workedOn[i][0]);
		tiles += shared.workedOn[i][0];
	}
	const bool ok = rc == CELL_OK && wrong == 0 && tiles == TILES;
	printf("\nHELLO_DAISY_DATAFLOW %s %s\n", what, ok ? "PASS" : "FAIL");
	return ok;
}

int main()
{
	uint32_t wrong;
	int passed = 0;

	printf("hello-daisy-dataflow: start\n");
	sys_spu_initialize(6, 0);
	memset(&shared, 0, sizeof(shared));
	for (uint32_t y = 0; y < HEIGHT; y++)
		for (uint32_t x = 0; x < WIDTH; x++)
			shared.in[y][x] = y << 16 | x;

	const Role ordered[] = { READER, WORKER, WORKER, WRITER };
	int rc = run(ordered, 4);
	wrong = 0;
	for (uint32_t tile = 0; tile < TILES; tile++)
		for (uint32_t y = 0; y < TILE; y++)
			for (uint32_t x = 0; x < TILE; x++)
				wrong += shared.list[tile].pixel[y][x] != pixel_of_tile(tile, y, x);
	passed += report("ordered", rc, wrong, 1, 2);

	memset(shared.workedOn, 0, sizeof(shared.workedOn));
	const Role together[] = { SHARED_WORKER, SHARED_WORKER, SHARED_WORKER };
	rc = run(together, 3);
	wrong = 0;
	for (uint32_t y = 0; y < HEIGHT; y++)
		for (uint32_t x = 0; x < WIDTH; x++)
			wrong += shared.out[y][x] != work(shared.in[y][x]);
	passed += report("shared", rc, wrong, 0, 2);

	printf("HELLO_DAISY_DATAFLOW DONE %d of 2\n", passed);
	return passed == 2 ? 0 : 1;
}
