/* cell/daisy.h - libdaisy, data streams between SPU threads, SPURS tasks and
 * PPU threads.  See cell/daisy/pipe.h for the port operations. */
#ifndef PS3TC_CELL_DAISY_H
#define PS3TC_CELL_DAISY_H

#include <cell/daisy/daisy_defs.h>
#include <cell/daisy/lock.h>
#include <cell/daisy/buffer.h>
#include <cell/daisy/local_buffer.h>
#include <cell/daisy/qctl.h>
#include <cell/daisy/lqctl.h>
#include <cell/daisy/lfqueue2_types.h>
#include <cell/daisy/ato_qctl.h>
#ifndef __SPU__
#include <sys/event.h>
#endif
#ifdef __SPU__
#include <cell/daisy/remote_buffer.h>
#include <cell/daisy/stride_remote_buffer.h>
#include <cell/daisy/snr_qctl.h>
#include <cell/daisy/priv_rw.h>
#include <cell/daisy/shm_rw.h>
#endif
#include <cell/daisy/pipe.h>
#include <cell/daisy/sync_pipe.h>
#ifdef __SPU__
#include <cell/daisy/glue.h>
#endif

#endif /* PS3TC_CELL_DAISY_H */
