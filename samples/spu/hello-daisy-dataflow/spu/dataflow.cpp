/* hello-daisy-dataflow, SPU side.  Arguments: Shared, role, SPU number. */
#include <stddef.h>
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <sys/spu_thread.h>
#include <cell/daisy.h>

#include "../source/dataflow.h"

using namespace cell::Daisy;

typedef Buffer::StrideRemote<Tile, TILES, TILE * 4> Picture;   /* one row of a tile per DMA list element */
typedef Buffer::Remote<Tile, TILES> TileList;
typedef Buffer::Remote<Tile, DEPTH> QueueBuffer;
typedef QueueControl::Atomic<DEPTH, INPUT> QueueIn;
typedef QueueControl::Atomic<DEPTH, OUTPUT> QueueOut;

static uint32_t worked, spuNumber;

static void work_on(Tile *to, const Tile *from)
{
	for (uint32_t y = 0; y < TILE; y++)
		for (uint32_t x = 0; x < TILE; x++)
			to->pixel[y][x] = work(from->pixel[y][x]);
	/* unequal speed: the tiles are finished out of order */
	const uint32_t start = spu_readch(SPU_RdDec);
	while (start - spu_readch(SPU_RdDec) < 400 * (1 + 5 * (spuNumber & 1)))
		;
	worked++;
}
static void work_on_tagged(TaggedData<Tile> *to, const TaggedData<Tile> *from)
{
	to->mTag = from->mTag;
	work_on((Tile *)&to->mContent, (const Tile *)&from->mContent);
}

static void reader(uint64_t shared)
{
	typedef QueueControl::PrivateMemoryReader<TILES> Control;
	typedef Pipe::OutPort<Picture, Control> Out;
	typedef ScatterPipe::InPort<QueueBuffer, QueueIn> In;

	Picture picture(shared + offsetof(Shared, in), 0, TILES_X);
	Control control;
	Out out(picture, control);
	QueueBuffer buffer(shared + offsetof(Shared, scatter), 8);
	QueueIn queue(shared + offsetof(Shared, queue[0]));
	In in(buffer, queue, shared + offsetof(Shared, interlock));

	Glue<Out, In, ONE_PORT, 2> glue;
	glue.addOutPort(out);
	glue.addInPort(in);
	while (glue.step(STALL) != TERMINATED)
		;
}

static void worker(uint64_t shared)
{
	typedef ScatterPipe::OutPort<QueueBuffer, QueueOut> Out;
	typedef GatherPipe::InPort<QueueBuffer, QueueIn> In;

	QueueBuffer from(shared + offsetof(Shared, scatter), 0), to(shared + offsetof(Shared, gather), 8);
	QueueOut queueOut(shared + offsetof(Shared, queue[0]));
	QueueIn queueIn(shared + offsetof(Shared, queue[1]));
	Out out(from, queueOut);
	In in(to, queueIn);

	Glue<Out, In, TWO_PORT, 2, 2> glue(&work_on_tagged);
	glue.addOutPort(out);
	glue.addInPort(in);
	while (glue.step(STALL) != TERMINATED)
		;
}

static void writer(uint64_t shared)
{
	typedef GatherPipe::OutPort<QueueBuffer, QueueOut> Out;
	typedef QueueControl::PrivateMemoryWriter<TILES> Control;
	typedef Pipe::InPort<TileList, Control> In;

	QueueBuffer buffer(shared + offsetof(Shared, gather), 0);
	QueueOut queue(shared + offsetof(Shared, queue[1]));
	Out out(buffer, queue, shared + offsetof(Shared, interlock));
	TileList list(shared + offsetof(Shared, list), 8);
	Control control;
	In in(list, control);

	Glue<Out, In> glue;
	glue.addOutPort(out);
	glue.addInPort(in);
	while (glue.step() != TERMINATED)
		;
}

/* The tag of a tile from a shared reader is its number in the picture, so it
 * goes back to the same place. */
static void shared_worker(uint64_t shared)
{
	typedef QueueControl::SharedMemoryReader<TILES> ControlOut;
	typedef QueueControl::SharedMemoryWriter<TILES> ControlIn;
	typedef ScatterPipe::OutPort<Picture, ControlOut> Out;
	typedef GatherPipe::InPort<Picture, ControlIn> In;

	Picture from(shared + offsetof(Shared, in), 0, TILES_X), to(shared + offsetof(Shared, out), 8, TILES_X);
	ControlOut controlOut(shared + offsetof(Shared, lockIn));
	ControlIn controlIn(shared + offsetof(Shared, lockIn));
	Out out(from, controlOut);
	In in(to, controlIn);

	Glue<Out, In, TWO_PORT, 2, 2> glue(&work_on_tagged);
	glue.addOutPort(out);
	glue.addInPort(in);
	while (glue.step(STALL) != TERMINATED)
		;
}

int main(uint64_t shared, uint64_t role, uint64_t number, uint64_t)
{
	spuNumber = (uint32_t)number;
	spu_writech(SPU_WrDec, 0xffffffff);
	switch (role) {
	case READER: reader(shared); break;
	case WORKER: worker(shared); break;
	case WRITER: writer(shared); break;
	default:     shared_worker(shared); break;
	}

	static uint32_t report[4] __attribute__((aligned(16)));
	report[0] = worked;
	mfc_put(report, shared + offsetof(Shared, workedOn) + 16 * spuNumber, sizeof(report), 0, 0, 0);
	mfc_write_tag_mask(1);
	mfc_read_tag_status_all();
	sys_spu_thread_exit(0);
	return 0;
}
