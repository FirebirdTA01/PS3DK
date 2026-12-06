#ifndef ADDR_JOB_H
#define ADDR_JOB_H
/* Shared by the PPU and the SPU of hello-spu-gcm-address.  Addresses are
 * 32-bit effective addresses (the SPU's uintptr_t); the job and result EAs
 * are 64-bit. */
#include <stdint.h>

enum { PROBES = 24, LABELS = 256, NOTIFIES = 8, REPORTS = 256, LABEL_GET = 200, LABEL_PUT = 201 };
#define REPORT_LOCAL_INDEX(k) ((uint32_t)(k) * 8u)              /* 0 .. 2040 */
#define REPORT_MAIN_INDEX(k)  ((uint32_t)(k) * 4099u)           /* 0 .. 1045245 */
#define GET_VALUE 0x12345678u
#define PUT_VALUE 0xCAFEF00Du

typedef struct AddrJob {
	uint64_t ea_table;        /* the eaAddress table of cellGcmGetOffsetTable */
	uint64_t out;             /* AddrOut */
	uint32_t label_base;      /* cellGcmGetLabelAddress(0) */
	uint32_t report_base;     /* cellGcmGetReportDataAddressLocation(0, LOCAL) */
	uint32_t local_address, local_size;
	uint32_t probe[PROBES];   /* addresses for cellGcmSpuAddressToOffset */
} __attribute__((aligned(128))) AddrJob;

typedef struct AddrOut {
	uint32_t label[LABELS];
	uint32_t notify[NOTIFIES];
	uint32_t report_local[REPORTS];
	uint32_t report_main[REPORTS];
	uint32_t offset[PROBES];
	int32_t rc[PROBES];
	uint32_t get_value;       /* label LABEL_GET read with the get vector */
	uint32_t get_vec[4], put_vec[4];
	uint32_t pad[19];
} __attribute__((aligned(128))) AddrOut;

#endif
