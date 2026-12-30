/* Host test of the audio port binding (sdk/libmstream/ms_port.c): which rings are
 * accepted, and the order of the block pairs. */
#include <stdio.h>
#include <string.h>

#include <cell/audio.h>
#include <cell/mstream.h>

#include "ms_names.h"
#include "ms_port.h"

static int failures, checks, sleeps;
#define CHECK(x) do { checks++; if (!(x)) { failures++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static uint64_t reader;
static int release_after;
void ms_set_error(int err) { (void)err; }
void ms_fatal(const char *call, const char *what, int value) { (void)call; (void)what; (void)value; }
/* the port plays on while the call sleeps */
int host_usleep(unsigned us);
int host_usleep(unsigned us) { (void)us; if (++sleeps == release_after) reader += 2; return 0; }

int main(void)
{
	static float ring[8 * 256 * 8];
	CellAudioPortParam param;
	CellAudioPortConfig c;
	memset(&param, 0, sizeof param);
	for (int blocks = 0; blocks <= 8; blocks++) {
		memset(&c, 0, sizeof c);
		c.nChannel = CELL_AUDIO_PORT_8CH; c.nBlock = (uint64_t)blocks;
		c.portAddr = (__typeof__(c.portAddr))(uintptr_t)ring; c.readIndexAddr = (__typeof__(c.readIndexAddr))(uintptr_t)&reader;
		CHECK((cellMSSystemConfigureLibAudio(&param, &c) == 0) == (blocks == 4 || blocks == 6 || blocks == 8));
	}
	c.nBlock = UINT64_C(1) << 32; CHECK(cellMSSystemConfigureLibAudio(&param, &c) == -1);
	c.nBlock = 8;
	c.readIndexAddr = 0; CHECK(cellMSSystemConfigureLibAudio(&param, &c) == -1);
	c.readIndexAddr = (__typeof__(c.readIndexAddr))(uintptr_t)&reader; CHECK(cellMSSystemConfigureLibAudio(&param, &c) == 0);
	float *a, *b;
	reader = 5; ms_port.bound = 0; a = b = ring; ms_port_period_blocks(&a, &b); CHECK(!a && !b); CHECK(cellMSSystemConfigureLibAudio(&param, &c) == 0);
	for (int i = 0; i < 2; i++) {   /* pairs 0 and 2, whatever block plays */
		ms_port_period_blocks(&a, &b); CHECK(a == ring + i * 2 * 256 * 8 && b == a + 256 * 8 && sleeps == 0);
	}
	release_after = 3;              /* pair 4 plays: wait until it has been played */
	ms_port_period_blocks(&a, &b); CHECK(a == ring + 4 * 256 * 8 && sleeps == 3);
	reader = 1; ms_port_period_blocks(&a, &b); CHECK(a == ring + 6 * 256 * 8);
	reader = 3; ms_port_period_blocks(&a, &b); CHECK(a == ring);
	printf("libmstream-port: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
