/*
 * mouse-compat-test.c - the PSL1GHT (<io/mouse.h>) and Cell (<cell/mouse.h>)
 * spellings of the mouse report records are one type: either spelling goes
 * to either API, the list count answers to both `count` and `list_num`, and
 * the info counts to both `max`/`connected` and `max_connect`/`now_connect`.
 * Layouts are the system's in both PPU data models.
 *
 * Compiled (not run) by mouse-compat-test.sh with -Wall -Wextra -Werror in
 * C99, C11 and C++17: a mismatch between the two spellings is an
 * incompatible-pointer error in C++ and a -Werror failure in C.
 */
#include <stddef.h>
#include <io/mouse.h>
#include <cell/mouse.h>

#if defined(__cplusplus)
#define LAYOUT_ASSERT(cond, msg) static_assert(cond, msg)
#else
#define LAYOUT_ASSERT(cond, msg) _Static_assert(cond, msg)
#endif

LAYOUT_ASSERT(sizeof(CellMouseDataList) == 52, "CellMouseDataList size");
LAYOUT_ASSERT(offsetof(CellMouseDataList, list_num) == 0, "CellMouseDataList.list_num offset");
LAYOUT_ASSERT(offsetof(CellMouseDataList, count) == 0, "CellMouseDataList.count offset");
LAYOUT_ASSERT(offsetof(CellMouseDataList, list) == 4, "CellMouseDataList.list offset");
LAYOUT_ASSERT(sizeof(CellMouseTabletDataList) == 548, "CellMouseTabletDataList size");
LAYOUT_ASSERT(offsetof(CellMouseTabletDataList, list_num) == 0, "CellMouseTabletDataList.list_num offset");
LAYOUT_ASSERT(offsetof(CellMouseTabletDataList, list) == 4, "CellMouseTabletDataList.list offset");
LAYOUT_ASSERT(sizeof(CellMouseTabletData) == 68, "CellMouseTabletData size");
LAYOUT_ASSERT(offsetof(CellMouseInfo, max_connect) == 0, "CellMouseInfo.max_connect offset");
LAYOUT_ASSERT(offsetof(CellMouseInfo, max) == 0, "CellMouseInfo.max offset");
LAYOUT_ASSERT(offsetof(CellMouseInfo, now_connect) == 4, "CellMouseInfo.now_connect offset");
LAYOUT_ASSERT(offsetof(CellMouseInfo, connected) == 4, "CellMouseInfo.connected offset");
LAYOUT_ASSERT(offsetof(CellMouseInfo, info) == 8, "CellMouseInfo.info offset");

#ifdef __cplusplus
extern "C" {
#endif
/* PSL1GHT records to the Cell API. */
int psl1ght_to_cell(void)
{
    mouseDataList d;
    mouseTabletDataList t;
    return cellMouseGetDataList(0, &d) + cellMouseGetTabletDataList(0, &t) +
           (int)(d.count + t.count);
}

/* Cell records to the PSL1GHT API. */
int cell_to_psl1ght(void)
{
    CellMouseList l;
    CellMouseDataList c;
    CellMouseTabletDataList ct;
    return ioMouseGetDataList(0, &l) + ioMouseGetDataList(0, &c) +
           ioMouseGetTabletDataList(0, &ct) + (int)(l.count + c.list_num + ct.list_num);
}

/* Cell records to the Cell API, with both count spellings. */
int cell_to_cell(void)
{
    CellMouseDataList c;
    CellMouseTabletDataList ct;
    return cellMouseGetDataList(0, &c) + cellMouseGetTabletDataList(0, &ct) +
           (int)(c.list_num + c.count + ct.list_num + ct.count);
}

/* The info record answers to both spellings of its counts. */
int info_names(void)
{
    CellMouseInfo i;
    mouseInfo m;
    return cellMouseGetInfo(&i) + ioMouseGetInfo(&m) +
           (int)(i.max_connect + i.now_connect + i.max + i.connected +
                 m.max_connect + m.now_connect);
}
#ifdef __cplusplus
}
#endif
