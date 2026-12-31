/* Host test of the libmstream Sulpha calls (sdk/libmstream/ms_sulpha_api.c): the
 * expected values are the measured ones, except where the comment says ours. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cell/mstream.h>

#include "ms_names.h"
#include "ms_lock.h"
#include <sys/synchronization.h>

static int last_error, failures, checks;
void ms_set_error(int err);
void ms_set_error(int err) { last_error = err; }

#define CHECK(x) do { checks++; if (!(x)) { failures++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)
#define FAILS(call, code) do { last_error = 0; CHECK((call) == -1); CHECK(last_error == (code)); } while (0)

enum { SIZE = 1024 * 1024 };

int main(void)
{
	unsigned char *mem = malloc(SIZE + 32);
	CellMSSulphaConfiguration cfg;
	CellMSSulpha3dObject shape;
	int i, bytes = 0;
	if (!mem) return 1;
	memset(&shape, 0, sizeof shape);

	_Static_assert(sizeof(CellMSSulphaConfiguration) == 1032, "configuration size");
	_Static_assert(sizeof(CellMSSulpha3dObject) == 32, "shape size");
	memset(&cfg, 0xEE, sizeof cfg);
	CHECK(cellMSSulphaSetDefaultConfig(&cfg) == 0);
	for (i = 0; i < 1032; i++) {
		int want = i < 16 || i == 1024 || i == 1025;
		bytes += ((unsigned char *)&cfg)[i] == want;
	}
	CHECK(bytes == 1032);
	FAILS(cellMSSulphaSetDefaultConfig(NULL), CELL_MS_ERROR_INVAL);

	/* before Init */
	CHECK(cellMSSulphaGetStatus() == CELL_MS_SULPHA_NOT_ENABLED);
	FAILS(cellMSSulphaNameObject(1, 0, "a"), CELL_MS_ERROR_NOFREESTREAMS);
	FAILS(cellMSSulphaNameStaticSample(mem, 4, "a"), CELL_MS_ERROR_NOFREESTREAMS);
	FAILS(cellMSSulphaFileDisconnect(), CELL_MS_ERROR_BADMODE);
	CHECK(cellMSSulphaAddComment("a") == 0);
	/* ours: the measured library stops here */
	FAILS(cellMSSulphaClearName(0), CELL_MS_ERROR_WRONGSTATE);
	FAILS(cellMSSulphaAdd3dShape(&shape), CELL_MS_ERROR_WRONGSTATE);
	FAILS(cellMSSulphaFileConnect("f", &cfg), CELL_MS_ERROR_WRONGSTATE);
	FAILS(cellMSSulphaDECI3Start(), CELL_MS_ERROR_WRONGSTATE);
	last_error = 0;
	cellMSSulphaDelete3dShape(0);
	CHECK(last_error == CELL_MS_ERROR_WRONGSTATE);

	FAILS(cellMSSulphaInit(NULL, SIZE, 4), CELL_MS_ERROR_INVAL);
	FAILS(cellMSSulphaInit(mem, SIZE, -1), CELL_MS_ERROR_INVAL);
	FAILS(cellMSSulphaInit(mem, SIZE - 1, 4), CELL_MS_ERROR_OUTOFRANGE);
	FAILS(cellMSSulphaInit(mem, SIZE, 0x7fffffff), CELL_MS_ERROR_OUTOFRANGE);   /* ours: the table must fit */
	CHECK(cellMSSulphaGetStatus() == CELL_MS_SULPHA_NOT_ENABLED);

	/* any alignment; nothing outside the memory is written, also with the largest table that fits */
	memset(mem, 0xA5, SIZE + 32);
	for (i = 0; i < 16; i++) {
		CHECK(cellMSSulphaInit(mem + i, SIZE, (SIZE - 1024 - 16) / 12) == 0);
		CHECK(mem[SIZE + i] == 0xA5);
		CHECK(i == 0 || mem[i - 1] == 0xA5);
		memset(mem, 0xA5, SIZE + 32);
	}

	CHECK(cellMSSulphaInit(mem + 4, SIZE, 4) == 0);
	CHECK(cellMSSulphaGetStatus() == CELL_MS_SULPHA_ENABLED_INACTIVE);
	CHECK(cellMSSulphaDECI3Start() == 0);
	CHECK(cellMSSulphaDECI3Start() == 0);
	CHECK(cellMSSulphaGetStatus() == CELL_MS_SULPHA_ENABLED_INACTIVE);
	CHECK(cellMSSulphaNameObject(1, 0, "stream0") == 0);
	CHECK(cellMSSulphaNameObject(1, 1, "stream1") == 1);
	CHECK(cellMSSulphaNameObject(2, 1, "sub1") == 2);
	CHECK(cellMSSulphaNameStaticSample(mem, 64, "sample") == 3);
	FAILS(cellMSSulphaNameObject(0, 0, "dsp0"), CELL_MS_ERROR_NOFREESTREAMS);   /* the sample is no (0, 0) object */
	CHECK(cellMSSulphaNameObject(1, 1, "again") == 1);
	CHECK(cellMSSulphaNameObject(2, 1, "again") == 2);
	FAILS(cellMSSulphaNameStaticSample(mem, 64, "sample"), CELL_MS_ERROR_NOFREESTREAMS);
	CHECK(cellMSSulphaClearName(0) == 0);
	CHECK(cellMSSulphaClearName(0) == 0);
	CHECK(cellMSSulphaNameObject(1, 2, "after clear") == 0);
	FAILS(cellMSSulphaClearName(4), CELL_MS_ERROR_INVAL);
	FAILS(cellMSSulphaClearName(-1), CELL_MS_ERROR_INVAL);
	FAILS(cellMSSulphaNameObject(1, 1, NULL), CELL_MS_ERROR_INVAL);

	CHECK(cellMSSulphaAdd3dShape(&shape) == 0);
	CHECK(cellMSSulphaAdd3dShape(&shape) == 1);
	cellMSSulphaDelete3dShape(0);
	CHECK(cellMSSulphaAdd3dShape(&shape) == 0);
	CHECK(cellMSSulphaAdd3dShape(&shape) == 2);
	/* ours: 1024 shapes at a time */
	for (i = 3; i < 1024; i++) CHECK(cellMSSulphaAdd3dShape(&shape) == i);
	FAILS(cellMSSulphaAdd3dShape(&shape), CELL_MS_ERROR_RESOURCEUNAVAIL);
	last_error = 0;
	cellMSSulphaDelete3dShape(1024);
	CHECK(last_error == CELL_MS_ERROR_INVAL);

	/* ours: no recording */
	FAILS(cellMSSulphaFileConnect("f", &cfg), CELL_MS_ERROR_RESOURCEUNAVAIL);
	CHECK(cellMSSulphaGetStatus() == CELL_MS_SULPHA_ENABLED_INACTIVE);
	FAILS(cellMSSulphaFileDisconnect(), CELL_MS_ERROR_BADMODE);

	/* after Shutdown the memory is the caller's: no call may write to it */
	cellMSSulphaShutdown();
	cellMSSulphaShutdown();
	CHECK(cellMSSulphaGetStatus() == CELL_MS_SULPHA_NOT_ENABLED);
	memset(mem, 0, SIZE + 32);                /* zero: a stale table would look empty */
	FAILS(cellMSSulphaNameObject(1, 0, "a"), CELL_MS_ERROR_NOFREESTREAMS);
	FAILS(cellMSSulphaClearName(0), CELL_MS_ERROR_WRONGSTATE);
	for (i = 0, bytes = 0; i < SIZE + 32; i++) bytes += mem[i] == 0;
	CHECK(bytes == SIZE + 32);
	CHECK(cellMSSulphaInit(mem, SIZE, 1) == 0);
	CHECK(cellMSSulphaNameObject(1, 7, "fresh") == 0);

	/* every call but the two that start and end it has the lock, and gives it back on each way out */
	CHECK(ms_lock_make() == 0);
#define LOCKS(call) do { const long before = host_lock_taken; (void)(call); CHECK(host_lock_taken > before && host_lock_depth == 0); } while (0)
	for (int on = 1; on >= 0; on--) {
		LOCKS(cellMSSulphaGetStatus()); LOCKS(cellMSSulphaDECI3Start()); LOCKS(cellMSSulphaFileConnect("a", &cfg)); LOCKS(cellMSSulphaFileConnect(0, 0));
		LOCKS(cellMSSulphaFileDisconnect()); LOCKS(cellMSSulphaSetDefaultConfig(&cfg)); LOCKS(cellMSSulphaSetDefaultConfig(0)); LOCKS(cellMSSulphaNameObject(1, 7, "a"));
		LOCKS(cellMSSulphaNameObject(1, 8, 0)); LOCKS(cellMSSulphaNameStaticSample(mem, 4, "a")); LOCKS(cellMSSulphaNameStaticSample(0, 4, "a")); LOCKS(cellMSSulphaClearName(0));
		LOCKS(cellMSSulphaClearName(-1)); LOCKS(cellMSSulphaAddComment("a")); LOCKS(cellMSSulphaAdd3dShape(&shape)); LOCKS(cellMSSulphaAdd3dShape(0));
		LOCKS((cellMSSulphaDelete3dShape(0), 0)); LOCKS((cellMSSulphaDelete3dShape(-1), 0));
		cellMSSulphaShutdown();
	}
	ms_lock_end();

	free(mem);
	printf("libmstream-sulpha: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
