/*! \file cell/mouse.h
 \brief Cell OS source-compat surface for cellMouse input.

  Provides cellMouse* function decls + Cell-named typedefs/constants
  on top of PSL1GHT's <io/mouse.h>.  Function symbols resolve through
  libio.a; types/constants are aliases over PSL1GHT's MouseData /
  MouseInfo layouts.
*/

#ifndef PS3TC_CELL_MOUSE_H
#define PS3TC_CELL_MOUSE_H
#include <cell/error.h>   /* CELL_OK */
#include <cell/mouse/error.h>
#include <cell/mouse/mouse_codes.h>
#include <cell/mouse/libmouse.h>

#include <stdint.h>
#include <io/mouse.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- type aliases ---------------------------------------------- */
typedef mouseData         CellMouseData;
typedef mouseInfo         CellMouseInfo;
typedef mouseRawData      CellMouseRawData;
typedef mouseTabletData   CellMouseTabletData;

/* Buffered reports (cellMouseGetDataList, cellMouseGetTabletDataList):
 * list_num entries are valid.  These are the very records <io/mouse.h>
 * declares (mouseDataList, mouseTabletDataList), so either spelling goes
 * to either API; `count` names the same word as list_num. */
typedef mouseDataList       CellMouseDataList;
typedef mouseTabletDataList CellMouseTabletDataList;

/* Earlier spelling of CellMouseDataList. */
typedef CellMouseDataList CellMouseList;

/* ---- constants -------------------------------------------------- */
/* The five status/data constants are defined in
 * <cell/mouse/mouse_codes.h> (included above) as plain numbers, so that
 * header compiles alone; the same values live in <io/mouse.h> under the
 * PSL1GHT spellings (MOUSE_MAX_CODES and the status bits). */
#define CELL_MOUSE_MAX_DATA_LIST            MOUSE_MAX_DATA_LIST

/* ---- entry points ---------------------------------------------- */
extern int32_t cellMouseInit(uint32_t max_connect);
extern int32_t cellMouseEnd(void);
extern int32_t cellMouseClearBuf(uint32_t port_no);
extern int32_t cellMouseGetInfo(CellMouseInfo *info);
extern int32_t cellMouseGetData(uint32_t port_no, CellMouseData *data);
extern int32_t cellMouseGetDataList(uint32_t port_no, CellMouseDataList *list);
extern int32_t cellMouseGetRawData(uint32_t port_no, CellMouseRawData *data);
extern int32_t cellMouseGetTabletDataList(uint32_t port_no, CellMouseTabletDataList *list);
extern int32_t cellMouseSetTabletMode(uint32_t port_no, uint32_t mode);
extern int32_t cellMouseInfoTabletMode(uint32_t port_no, CellMouseInfoTablet *info);

#ifdef __cplusplus
}
#endif

#endif  /* PS3TC_CELL_MOUSE_H */
