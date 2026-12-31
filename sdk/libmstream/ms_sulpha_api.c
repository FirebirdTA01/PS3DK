/* libmstream: the calls for the Sulpha audio debugger (batch 3).  See docs/sdk/libmstream.md.
 *
 * Sulpha is a PC program that shows streams, buses and effects while a title
 * runs.  This library has no link to it, so the calls do the bookkeeping a title
 * can observe (status, IDs, limits, error codes) and send nothing: the debug link
 * starts and stays unconnected, and recording to a file is refused.  A title that
 * starts Sulpha and ignores the results, as is usual, runs the same with it.
 *
 * Return values, limits and error codes are measured, except the number of shapes
 * and where noted.  Where the measured
 * library stops the program (calls before cellMSSulphaInit), these calls fail
 * with CELL_MS_ERROR_WRONGSTATE. */
#include <stdint.h>
#include <string.h>

#include <cell/mstream.h>

#include "ms_names.h"
#include "ms_lock.h"

void ms_set_error(int err);

#define MIN_MEMORY (1024 * 1024)
#define MAX_SHAPES 1024      /* a limit of this library; no limit of the measured one is known */

/* Both tables live in the memory that the title gives to cellMSSulphaInit. */
typedef struct { int32_t used, type, location; } name_slot;

static name_slot *names;
static unsigned char *shapes;
static int name_count;
static int enabled;

static int fail(int err)
{
	ms_set_error(err);
	return -1;
}

int cellMSSulphaInit(void *memoryAddr, int memorySize, int namedObjects)
{
	if (!memoryAddr || namedObjects < 0) return fail(CELL_MS_ERROR_INVAL);
	uintptr_t start = ((uintptr_t)memoryAddr + 15) & ~(uintptr_t)15;
	if (memorySize < MIN_MEMORY ||
	    (uint64_t)namedObjects * sizeof(name_slot) + MAX_SHAPES + 16 > (uint64_t)memorySize)
		return fail(CELL_MS_ERROR_OUTOFRANGE);
	names = (name_slot *)start;
	shapes = (unsigned char *)(names + namedObjects);
	name_count = namedObjects;
	memset(names, 0, (size_t)namedObjects * sizeof(name_slot));
	memset(shapes, 0, MAX_SHAPES);
	enabled = 1;
	return 0;
}

/* The memory belongs to the title again after this call, so nothing may point to it. */
void cellMSSulphaShutdown(void)
{
	enabled = 0;
	names = 0;
	shapes = 0;
	name_count = 0;
}

int cellMSSulphaGetStatus(void)
{
	MS_LOCKED();
	return enabled ? CELL_MS_SULPHA_ENABLED_INACTIVE : CELL_MS_SULPHA_NOT_ENABLED;
}

int cellMSSulphaDECI3Start(void)
{
	MS_LOCKED();
	return enabled ? 0 : fail(CELL_MS_ERROR_WRONGSTATE);
}

int cellMSSulphaFileConnect(const char *fileName, const CellMSSulphaConfiguration *configuration)
{
	MS_LOCKED();
	if (!enabled) return fail(CELL_MS_ERROR_WRONGSTATE);
	if (!fileName || !configuration) return fail(CELL_MS_ERROR_INVAL);
	return fail(CELL_MS_ERROR_RESOURCEUNAVAIL);
}

int cellMSSulphaFileDisconnect(void)
{
	MS_LOCKED();
	return fail(CELL_MS_ERROR_BADMODE);      /* no file is ever connected */
}

int cellMSSulphaSetDefaultConfig(CellMSSulphaConfiguration *config)
{
	MS_LOCKED();
	if (!config) return fail(CELL_MS_ERROR_INVAL);
	memset(config, 0, sizeof *config);
	memset(config->sendSubData[0], 1, sizeof config->sendSubData[0]);    /* the master bus, dry and wet */
	config->compressBusToADPCM = 1;
	config->sendDebugInformation = 1;
	return 0;
}

static int take_slot(int type, int location)
{
	for (int i = 0; i < name_count; i++)
		if (!names[i].used) {
			names[i].used = 1;
			names[i].type = type;
			names[i].location = location;
			return i;
		}
	return fail(CELL_MS_ERROR_NOFREESTREAMS);
}

/* An object that has a name keeps its ID when it is named again. */
int cellMSSulphaNameObject(int type, int location, const char *Name)
{
	MS_LOCKED();
	if (!Name) return fail(CELL_MS_ERROR_INVAL);
	for (int i = 0; i < name_count; i++)
		if (names[i].used == 1 && names[i].type == type && names[i].location == location) return i;
	return take_slot(type, location);
}

/* Every call takes a new ID, also for a sample that has a name. */
int cellMSSulphaNameStaticSample(void *location, int size, const char *Name)
{
	MS_LOCKED();
	(void)size;
	if (!location || !Name) return fail(CELL_MS_ERROR_INVAL);
	int id = take_slot(0, 0);
	if (id >= 0) names[id].used = 2;         /* never equal to a named object */
	return id;
}

int cellMSSulphaClearName(int ID)
{
	MS_LOCKED();
	if (!enabled) return fail(CELL_MS_ERROR_WRONGSTATE);
	if (ID < 0 || ID >= name_count) return fail(CELL_MS_ERROR_INVAL);
	names[ID].used = 0;
	return 0;
}

int cellMSSulphaAddComment(const char *str)
{
	MS_LOCKED();
	(void)str;
	return 0;
}

int cellMSSulphaAdd3dShape(CellMSSulpha3dObject *object)
{
	MS_LOCKED();
	if (!enabled) return fail(CELL_MS_ERROR_WRONGSTATE);
	if (!object) return fail(CELL_MS_ERROR_INVAL);
	for (int i = 0; i < MAX_SHAPES; i++)
		if (!shapes[i]) {
			shapes[i] = 1;
			return i;
		}
	return fail(CELL_MS_ERROR_RESOURCEUNAVAIL);
}

void cellMSSulphaDelete3dShape(int id)
{
	MS_LOCKED();
	if (!enabled) { ms_set_error(CELL_MS_ERROR_WRONGSTATE); return; }
	if (id < 0 || id >= MAX_SHAPES) { ms_set_error(CELL_MS_ERROR_INVAL); return; }
	shapes[id] = 0;
}
