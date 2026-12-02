/*
 * PS3 Custom Toolchain - io/mouse.h
 *
 * PSL1GHT-named mouse input surface (ioMouse*, mouse* records).  Owned by
 * the SDK and installed over the PSL1GHT copy, so that the PSL1GHT and the
 * Cell spellings of each record are ONE type: <cell/mouse.h> declares
 * CellMouseDataList and CellMouseTabletDataList as these same records, and
 * code may pass either spelling to either API.
 *
 * The buffered-report lists carry their entry count in one word reachable
 * as `count` (the PSL1GHT name) and `list_num` (the platform name).
 * Layouts are unchanged from the PSL1GHT records and match the system's.
 */

#ifndef __LV2_MOUSE_H__
#define __LV2_MOUSE_H__

#include <ppu-types.h>

#define MAX_MICE            127
#define MOUSE_MAX_CODES     64
#define MOUSE_MAX_DATA_LIST (8)

#ifdef __cplusplus
extern "C" {
#endif

typedef struct _mouse_info
{
    __extension__ union {       /* mice allowed to connect */
        u32 max;
        u32 max_connect;        /* the system header's name */
    };
    __extension__ union {       /* mice connected now */
        u32 connected;
        u32 now_connect;        /* the system header's name */
    };
    u32 info;                   /* bit 0: the system intercepts the mouse */
    u16 vendor_id[MAX_MICE];
    u16 product_id[MAX_MICE];
    u8  status[MAX_MICE];       /* 0: not connected, 1: connected */
} mouseInfo;

typedef struct _mouse_info_tablet
{
    u32 supported;
    u32 mode;
} mouseInfoTablet;

typedef struct _mouse_raw_data
{
    s32 len;
    u8  data[MOUSE_MAX_CODES];
} mouseRawData;

typedef struct _mouse_data
{
    u8 update;
    u8 buttons;
    s8 x_axis;
    s8 y_axis;
    s8 wheel;
    s8 tilt;
} mouseData;

typedef struct _mouse_data_list
{
    __extension__ union {
        u32 count;
        u32 list_num;
    };
    mouseData list[MOUSE_MAX_DATA_LIST];
} mouseDataList;

typedef struct _mouse_tablet_data
{
    s32 len;
    u8  data[MOUSE_MAX_CODES];
} mouseTabletData;

typedef struct _mouse_tablet_data_list
{
    __extension__ union {
        u32 count;
        u32 list_num;
    };
    mouseTabletData list[MOUSE_MAX_DATA_LIST];
} mouseTabletDataList;

s32 ioMouseInit(u32 max);
s32 ioMouseEnd(void);
s32 ioMouseClearBuf(u32 port);
s32 ioMouseGetInfo(mouseInfo *info);
s32 ioMouseGetRawData(u32 port, mouseRawData *rawData);
s32 ioMouseGetData(u32 port, mouseData *data);
s32 ioMouseGetDataList(u32 port, mouseDataList *dataList);
s32 ioMouseGetTabletDataList(u32 port, mouseTabletDataList *tabletDataList);
s32 ioMouseInfoTabletMode(u32 port, mouseInfoTablet *infoTablet);
s32 ioMouseSetTabletMode(u32 port, u32 mode);

#ifdef __cplusplus
}
#endif

#endif
