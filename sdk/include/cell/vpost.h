/* cell/vpost.h — cellVpost video post-processing.
 *
 * Independent header. 5 entry points: QueryAttr / Open / OpenEx /
 * Close / Exec.  Handles colour-space conversion (CSC), video
 * scaling (VSC), interlace-to-progressive conversion (IPC), and
 * entry-module (ENT) chains.
 *
 * Pointer fields crossing the SPRX boundary carry ATTRIBUTE_PRXPTR;
 * size_t fields are uint32_t (SPRX 32-bit-pointer ABI).
 */
#ifndef __PS3DK_CELL_VPOST_H__
#define __PS3DK_CELL_VPOST_H__

#include <errno.h>
#include <stdio.h>

#include <stdint.h>
#include <stddef.h>
#include <cell/error.h>

#ifdef __PPU__
#include <ppu-types.h>
typedef struct CellSpurs CellSpurs;
#else
#ifndef ATTRIBUTE_PRXPTR
#define ATTRIBUTE_PRXPTR
#endif
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ---- error codes ------------------------------------------------ */
#define CELL_VPOST_ERROR_Q_ARG_CFG_NULL     CELL_ERROR_CAST(0x80610410)
#define CELL_VPOST_ERROR_Q_ARG_CFG_INVALID  CELL_ERROR_CAST(0x80610411)
#define CELL_VPOST_ERROR_Q_ARG_ATTR_NULL    CELL_ERROR_CAST(0x80610412)
#define CELL_VPOST_ERROR_O_ARG_CFG_NULL     CELL_ERROR_CAST(0x80610440)
#define CELL_VPOST_ERROR_O_ARG_CFG_INVALID  CELL_ERROR_CAST(0x80610441)
#define CELL_VPOST_ERROR_O_ARG_RSRC_NULL    CELL_ERROR_CAST(0x80610442)
#define CELL_VPOST_ERROR_O_ARG_RSRC_INVALID CELL_ERROR_CAST(0x80610443)
#define CELL_VPOST_ERROR_O_ARG_HDL_NULL     CELL_ERROR_CAST(0x80610444)

/* ---- error codes (measured), five families ---------------- */
/* CELL_VPOST_ERROR_* */
#define CELL_VPOST_ERROR_O_FATAL_QUERY_FAIL                  CELL_ERROR_CAST(0x80610460)
#define CELL_VPOST_ERROR_O_FATAL_CREATEMON_FAIL              CELL_ERROR_CAST(0x80610461)
#define CELL_VPOST_ERROR_O_FATAL_INITSPURS_FAIL              CELL_ERROR_CAST(0x80610462)
#define CELL_VPOST_ERROR_C_FATAL_FINSPURS_FAIL               CELL_ERROR_CAST(0x80610463)
#define CELL_VPOST_ERROR_C_ARG_HDL_NULL                      CELL_ERROR_CAST(0x80610470)
#define CELL_VPOST_ERROR_C_ARG_HDL_INVALID                   CELL_ERROR_CAST(0x80610471)
#define CELL_VPOST_ERROR_C_FATAL_LOCKMON_FAIL                CELL_ERROR_CAST(0x80610490)
#define CELL_VPOST_ERROR_C_FATAL_UNLOCKMON_FAIL              CELL_ERROR_CAST(0x80610491)
#define CELL_VPOST_ERROR_C_FATAL_DESTROYMON_FAIL             CELL_ERROR_CAST(0x80610492)
#define CELL_VPOST_ERROR_E_ARG_HDL_NULL                      CELL_ERROR_CAST(0x806104a0)
#define CELL_VPOST_ERROR_E_ARG_HDL_INVALID                   CELL_ERROR_CAST(0x806104a1)
#define CELL_VPOST_ERROR_E_ARG_INPICBUF_NULL                 CELL_ERROR_CAST(0x806104a2)
#define CELL_VPOST_ERROR_E_ARG_INPICBUF_INVALID              CELL_ERROR_CAST(0x806104a3)
#define CELL_VPOST_ERROR_E_ARG_CTRL_NULL                     CELL_ERROR_CAST(0x806104a4)
#define CELL_VPOST_ERROR_E_ARG_CTRL_INVALID                  CELL_ERROR_CAST(0x806104a5)
#define CELL_VPOST_ERROR_E_ARG_OUTPICBUF_NULL                CELL_ERROR_CAST(0x806104a6)
#define CELL_VPOST_ERROR_E_ARG_OUTPICBUF_INVALID             CELL_ERROR_CAST(0x806104a7)
#define CELL_VPOST_ERROR_E_ARG_PICINFO_NULL                  CELL_ERROR_CAST(0x806104a8)
#define CELL_VPOST_ERROR_E_FATAL_LOCKMON_FAIL                CELL_ERROR_CAST(0x806104c0)
#define CELL_VPOST_ERROR_E_FATAL_UNLOCKMON_FAIL              CELL_ERROR_CAST(0x806104c1)

/* CELL_VPOST_CSC_ERROR_* */
#define CELL_VPOST_CSC_ERROR_Q_ARG_ATTR_NULL                 CELL_ERROR_CAST(0x80618410)
#define CELL_VPOST_CSC_ERROR_O_ARG_RSRC_NULL                 CELL_ERROR_CAST(0x80618440)
#define CELL_VPOST_CSC_ERROR_O_ARG_RSRC_INVALID              CELL_ERROR_CAST(0x80618441)
#define CELL_VPOST_CSC_ERROR_O_ARG_HDL_NULL                  CELL_ERROR_CAST(0x80618442)
#define CELL_VPOST_CSC_ERROR_O_FATAL_QUERY_FAIL              CELL_ERROR_CAST(0x80618460)
#define CELL_VPOST_CSC_ERROR_O_FATAL_CSPUCORE_FAIL           CELL_ERROR_CAST(0x80618461)
#define CELL_VPOST_CSC_ERROR_C_ARG_HDL_NULL                  CELL_ERROR_CAST(0x80618470)
#define CELL_VPOST_CSC_ERROR_C_ARG_HDL_INVALID               CELL_ERROR_CAST(0x80618471)
#define CELL_VPOST_CSC_ERROR_C_FATAL_SNDCMD_FAIL             CELL_ERROR_CAST(0x80618490)
#define CELL_VPOST_CSC_ERROR_C_FATAL_RCVRES_FAIL             CELL_ERROR_CAST(0x80618491)
#define CELL_VPOST_CSC_ERROR_C_FATAL_DSPUCORE_FAIL           CELL_ERROR_CAST(0x80618492)
#define CELL_VPOST_CSC_ERROR_E_ARG_HDL_NULL                  CELL_ERROR_CAST(0x806184a0)
#define CELL_VPOST_CSC_ERROR_E_ARG_HDL_INVALID               CELL_ERROR_CAST(0x806184a1)
#define CELL_VPOST_CSC_ERROR_E_ARG_INPICBUF_NULL             CELL_ERROR_CAST(0x806184a2)
#define CELL_VPOST_CSC_ERROR_E_ARG_INPICBUF_INVALID          CELL_ERROR_CAST(0x806184a3)
#define CELL_VPOST_CSC_ERROR_E_ARG_INPICINFO_NULL            CELL_ERROR_CAST(0x806184a4)
#define CELL_VPOST_CSC_ERROR_E_ARG_INPICINFO_INVALID         CELL_ERROR_CAST(0x806184a5)
#define CELL_VPOST_CSC_ERROR_E_ARG_CTRL_NULL                 CELL_ERROR_CAST(0x806184a6)
#define CELL_VPOST_CSC_ERROR_E_ARG_CTRL_INVALID              CELL_ERROR_CAST(0x806184a7)
#define CELL_VPOST_CSC_ERROR_E_ARG_COMB_INVALID              CELL_ERROR_CAST(0x806184a8)
#define CELL_VPOST_CSC_ERROR_E_ARG_OUTPICBUF_NULL            CELL_ERROR_CAST(0x806184a9)
#define CELL_VPOST_CSC_ERROR_E_ARG_OUTPICBUF_INVALID         CELL_ERROR_CAST(0x806184aa)
#define CELL_VPOST_CSC_ERROR_E_ARG_OUTPICINFO_NULL           CELL_ERROR_CAST(0x806184ab)
#define CELL_VPOST_CSC_ERROR_E_FATAL_SNDCMD_FAIL             CELL_ERROR_CAST(0x806184c0)
#define CELL_VPOST_CSC_ERROR_E_FATAL_RCVRES_FAIL             CELL_ERROR_CAST(0x806184c1)
#define CELL_VPOST_CSC_ERROR_E_FATAL_SPUCORE_FAIL            CELL_ERROR_CAST(0x806184c2)

/* CELL_VPOST_ENT_ERROR_* */
#define CELL_VPOST_ENT_ERROR_Q_ARG_ATTR_NULL                 CELL_ERROR_CAST(0x80618110)
#define CELL_VPOST_ENT_ERROR_O_ARG_RSRC_NULL                 CELL_ERROR_CAST(0x80618140)
#define CELL_VPOST_ENT_ERROR_O_ARG_RSRC_INVALID              CELL_ERROR_CAST(0x80618141)
#define CELL_VPOST_ENT_ERROR_O_ARG_HDL_NULL                  CELL_ERROR_CAST(0x80618142)
#define CELL_VPOST_ENT_ERROR_O_FATAL_QUERY_FAIL              CELL_ERROR_CAST(0x80618160)
#define CELL_VPOST_ENT_ERROR_O_FATAL_CSPUCORE_FAIL           CELL_ERROR_CAST(0x80618161)
#define CELL_VPOST_ENT_ERROR_C_ARG_HDL_NULL                  CELL_ERROR_CAST(0x80618170)
#define CELL_VPOST_ENT_ERROR_C_ARG_HDL_INVALID               CELL_ERROR_CAST(0x80618171)
#define CELL_VPOST_ENT_ERROR_C_FATAL_SNDCMD_FAIL             CELL_ERROR_CAST(0x80618190)
#define CELL_VPOST_ENT_ERROR_C_FATAL_RCVRES_FAIL             CELL_ERROR_CAST(0x80618191)
#define CELL_VPOST_ENT_ERROR_C_FATAL_DSPUCORE_FAIL           CELL_ERROR_CAST(0x80618192)
#define CELL_VPOST_ENT_ERROR_E_ARG_HDL_NULL                  CELL_ERROR_CAST(0x806181a0)
#define CELL_VPOST_ENT_ERROR_E_ARG_HDL_INVALID               CELL_ERROR_CAST(0x806181a1)
#define CELL_VPOST_ENT_ERROR_E_ARG_INPICBUF_NULL             CELL_ERROR_CAST(0x806181a2)
#define CELL_VPOST_ENT_ERROR_E_ARG_INPICBUF_INVALID          CELL_ERROR_CAST(0x806181a3)
#define CELL_VPOST_ENT_ERROR_E_ARG_INPICINFO_NULL            CELL_ERROR_CAST(0x806181a4)
#define CELL_VPOST_ENT_ERROR_E_ARG_INPICINFO_INVALID         CELL_ERROR_CAST(0x806181a5)
#define CELL_VPOST_ENT_ERROR_E_ARG_CTRL_NULL                 CELL_ERROR_CAST(0x806181a6)
#define CELL_VPOST_ENT_ERROR_E_ARG_CTRL_INVALID              CELL_ERROR_CAST(0x806181a7)
#define CELL_VPOST_ENT_ERROR_E_ARG_COMB_INVALID              CELL_ERROR_CAST(0x806181a8)
#define CELL_VPOST_ENT_ERROR_E_ARG_OUTPICBUF_NULL            CELL_ERROR_CAST(0x806181a9)
#define CELL_VPOST_ENT_ERROR_E_ARG_OUTPICBUF_INVALID         CELL_ERROR_CAST(0x806181aa)
#define CELL_VPOST_ENT_ERROR_E_ARG_OUTPICINFO_NULL           CELL_ERROR_CAST(0x806181ab)
#define CELL_VPOST_ENT_ERROR_E_FATAL_SNDCMD_FAIL             CELL_ERROR_CAST(0x806181c0)
#define CELL_VPOST_ENT_ERROR_E_FATAL_RCVRES_FAIL             CELL_ERROR_CAST(0x806181c1)
#define CELL_VPOST_ENT_ERROR_E_FATAL_SPUCORE_FAIL            CELL_ERROR_CAST(0x806181c2)

/* CELL_VPOST_IPC_ERROR_* */
#define CELL_VPOST_IPC_ERROR_Q_ARG_ATTR_NULL                 CELL_ERROR_CAST(0x80618210)
#define CELL_VPOST_IPC_ERROR_O_ARG_RSRC_NULL                 CELL_ERROR_CAST(0x80618240)
#define CELL_VPOST_IPC_ERROR_O_ARG_RSRC_INVALID              CELL_ERROR_CAST(0x80618241)
#define CELL_VPOST_IPC_ERROR_O_ARG_HDL_NULL                  CELL_ERROR_CAST(0x80618242)
#define CELL_VPOST_IPC_ERROR_O_FATAL_QUERY_FAIL              CELL_ERROR_CAST(0x80618260)
#define CELL_VPOST_IPC_ERROR_O_FATAL_CSPUCORE_FAIL           CELL_ERROR_CAST(0x80618261)
#define CELL_VPOST_IPC_ERROR_C_ARG_HDL_NULL                  CELL_ERROR_CAST(0x80618270)
#define CELL_VPOST_IPC_ERROR_C_ARG_HDL_INVALID               CELL_ERROR_CAST(0x80618271)
#define CELL_VPOST_IPC_ERROR_C_FATAL_SNDCMD_FAIL             CELL_ERROR_CAST(0x80618290)
#define CELL_VPOST_IPC_ERROR_C_FATAL_RCVRES_FAIL             CELL_ERROR_CAST(0x80618291)
#define CELL_VPOST_IPC_ERROR_C_FATAL_DSPUCORE_FAIL           CELL_ERROR_CAST(0x80618292)
#define CELL_VPOST_IPC_ERROR_E_ARG_HDL_NULL                  CELL_ERROR_CAST(0x806182a0)
#define CELL_VPOST_IPC_ERROR_E_ARG_HDL_INVALID               CELL_ERROR_CAST(0x806182a1)
#define CELL_VPOST_IPC_ERROR_E_ARG_INPICBUF_NULL             CELL_ERROR_CAST(0x806182a2)
#define CELL_VPOST_IPC_ERROR_E_ARG_INPICBUF_INVALID          CELL_ERROR_CAST(0x806182a3)
#define CELL_VPOST_IPC_ERROR_E_ARG_INPICINFO_NULL            CELL_ERROR_CAST(0x806182a4)
#define CELL_VPOST_IPC_ERROR_E_ARG_INPICINFO_INVALID         CELL_ERROR_CAST(0x806182a5)
#define CELL_VPOST_IPC_ERROR_E_ARG_CTRL_NULL                 CELL_ERROR_CAST(0x806182a6)
#define CELL_VPOST_IPC_ERROR_E_ARG_CTRL_INVALID              CELL_ERROR_CAST(0x806182a7)
#define CELL_VPOST_IPC_ERROR_E_ARG_COMB_INVALID              CELL_ERROR_CAST(0x806182a8)
#define CELL_VPOST_IPC_ERROR_E_ARG_OUTPICBUF_NULL            CELL_ERROR_CAST(0x806182a9)
#define CELL_VPOST_IPC_ERROR_E_ARG_OUTPICBUF_INVALID         CELL_ERROR_CAST(0x806182aa)
#define CELL_VPOST_IPC_ERROR_E_ARG_OUTPICINFO_NULL           CELL_ERROR_CAST(0x806182ab)
#define CELL_VPOST_IPC_ERROR_E_FATAL_SNDCMD_FAIL             CELL_ERROR_CAST(0x806182c0)
#define CELL_VPOST_IPC_ERROR_E_FATAL_RCVRES_FAIL             CELL_ERROR_CAST(0x806182c1)
#define CELL_VPOST_IPC_ERROR_E_FATAL_SPUCORE_FAIL            CELL_ERROR_CAST(0x806182c2)

/* CELL_VPOST_VSC_ERROR_* */
#define CELL_VPOST_VSC_ERROR_Q_ARG_ATTR_NULL                 CELL_ERROR_CAST(0x80618310)
#define CELL_VPOST_VSC_ERROR_O_ARG_RSRC_NULL                 CELL_ERROR_CAST(0x80618340)
#define CELL_VPOST_VSC_ERROR_O_ARG_RSRC_INVALID              CELL_ERROR_CAST(0x80618341)
#define CELL_VPOST_VSC_ERROR_O_ARG_HDL_NULL                  CELL_ERROR_CAST(0x80618342)
#define CELL_VPOST_VSC_ERROR_O_FATAL_QUERY_FAIL              CELL_ERROR_CAST(0x80618360)
#define CELL_VPOST_VSC_ERROR_O_FATAL_CSPUCORE_FAIL           CELL_ERROR_CAST(0x80618361)
#define CELL_VPOST_VSC_ERROR_C_ARG_HDL_NULL                  CELL_ERROR_CAST(0x80618370)
#define CELL_VPOST_VSC_ERROR_C_ARG_HDL_INVALID               CELL_ERROR_CAST(0x80618371)
#define CELL_VPOST_VSC_ERROR_C_FATAL_SNDCMD_FAIL             CELL_ERROR_CAST(0x80618390)
#define CELL_VPOST_VSC_ERROR_C_FATAL_RCVRES_FAIL             CELL_ERROR_CAST(0x80618391)
#define CELL_VPOST_VSC_ERROR_C_FATAL_DSPUCORE_FAIL           CELL_ERROR_CAST(0x80618392)
#define CELL_VPOST_VSC_ERROR_E_ARG_HDL_NULL                  CELL_ERROR_CAST(0x806183a0)
#define CELL_VPOST_VSC_ERROR_E_ARG_HDL_INVALID               CELL_ERROR_CAST(0x806183a1)
#define CELL_VPOST_VSC_ERROR_E_ARG_INPICBUF_NULL             CELL_ERROR_CAST(0x806183a2)
#define CELL_VPOST_VSC_ERROR_E_ARG_INPICBUF_INVALID          CELL_ERROR_CAST(0x806183a3)
#define CELL_VPOST_VSC_ERROR_E_ARG_INPICINFO_NULL            CELL_ERROR_CAST(0x806183a4)
#define CELL_VPOST_VSC_ERROR_E_ARG_INPICINFO_INVALID         CELL_ERROR_CAST(0x806183a5)
#define CELL_VPOST_VSC_ERROR_E_ARG_CTRL_NULL                 CELL_ERROR_CAST(0x806183a6)
#define CELL_VPOST_VSC_ERROR_E_ARG_CTRL_INVALID              CELL_ERROR_CAST(0x806183a7)
#define CELL_VPOST_VSC_ERROR_E_ARG_COMB_INVALID              CELL_ERROR_CAST(0x806183a8)
#define CELL_VPOST_VSC_ERROR_E_ARG_OUTPICBUF_NULL            CELL_ERROR_CAST(0x806183a9)
#define CELL_VPOST_VSC_ERROR_E_ARG_OUTPICBUF_INVALID         CELL_ERROR_CAST(0x806183aa)
#define CELL_VPOST_VSC_ERROR_E_ARG_OUTPICINFO_NULL           CELL_ERROR_CAST(0x806183ab)
#define CELL_VPOST_VSC_ERROR_E_FATAL_SNDCMD_FAIL             CELL_ERROR_CAST(0x806183c0)
#define CELL_VPOST_VSC_ERROR_E_FATAL_RCVRES_FAIL             CELL_ERROR_CAST(0x806183c1)
#define CELL_VPOST_VSC_ERROR_E_FATAL_SPUCORE_FAIL            CELL_ERROR_CAST(0x806183c2)

/* ---- handle ----------------------------------------------------- */
typedef uint32_t CellVpostHandle;

/* ---- enums / structs (curated — full set in reference) ----------- */

typedef enum {
    CELL_VPOST_PIC_DEPTH_8,
} CellVpostPictureDepth;

typedef enum {
    CELL_VPOST_PIC_FMT_IN_YUV420_PLANAR,
} CellVpostPictureFormatIn;

typedef enum {
    CELL_VPOST_PIC_FMT_OUT_RGBA_ILV,
    CELL_VPOST_PIC_FMT_OUT_YUV420_PLANAR,
} CellVpostPictureFormatOut;

typedef enum {
    CELL_VPOST_PIC_STRUCT_PFRM,
    CELL_VPOST_PIC_STRUCT_IFRM,
    CELL_VPOST_PIC_STRUCT_ITOP,
    CELL_VPOST_PIC_STRUCT_IBTM,
} CellVpostPictureStructure;

typedef enum {
    CELL_VPOST_EXEC_TYPE_PFRM_PFRM,
    CELL_VPOST_EXEC_TYPE_PTOP_ITOP,
    CELL_VPOST_EXEC_TYPE_PBTM_IBTM,
    CELL_VPOST_EXEC_TYPE_ITOP_PFRM,
    CELL_VPOST_EXEC_TYPE_IBTM_PFRM,
    CELL_VPOST_EXEC_TYPE_IFRM_IFRM,
    CELL_VPOST_EXEC_TYPE_ITOP_ITOP,
    CELL_VPOST_EXEC_TYPE_IBTM_IBTM,
} CellVpostExecType;

typedef enum {
    CELL_VPOST_CHROMA_POS_TYPE_A,
    CELL_VPOST_CHROMA_POS_TYPE_B,
} CellVpostChromaPositionType;

typedef enum {
    CELL_VPOST_SCAN_TYPE_P,
    CELL_VPOST_SCAN_TYPE_I,
} CellVpostScanType;

typedef enum {
    CELL_VPOST_QUANT_RANGE_FULL,
    CELL_VPOST_QUANT_RANGE_BROADCAST,
} CellVpostQuantRange;

typedef enum {
    CELL_VPOST_COLOR_MATRIX_BT601,
    CELL_VPOST_COLOR_MATRIX_BT709,
} CellVpostColorMatrix;

typedef enum {
    CELL_VPOST_SCALER_TYPE_BILINEAR,
    CELL_VPOST_SCALER_TYPE_LINEAR_SHARP,
    CELL_VPOST_SCALER_TYPE_2X4TAP,
    CELL_VPOST_SCALER_TYPE_8X4TAP,
} CellVpostScalerType;

typedef enum {
    CELL_VPOST_IPC_TYPE_DOUBLING,
    CELL_VPOST_IPC_TYPE_LINEAR,
    CELL_VPOST_IPC_TYPE_MAVG,
} CellVpostIpcType;

typedef struct {
    uint32_t                 inMaxWidth, inMaxHeight;
    CellVpostPictureDepth    inDepth;
    CellVpostPictureFormatIn inPicFmt;
    uint32_t                 outMaxWidth, outMaxHeight;
    CellVpostPictureDepth    outDepth;
    CellVpostPictureFormatOut outPicFmt;
    uint32_t                 reserved1, reserved2;
} CellVpostCfgParam;

typedef struct {
    uint32_t memSize;
    uint8_t  delay;
    uint32_t vpostVerUpper;
    uint32_t vpostVerLower;
} CellVpostAttr;

typedef struct {
    void     *memAddr            ATTRIBUTE_PRXPTR;
    uint32_t  memSize;
    int32_t   ppuThreadPriority;
    uint32_t  ppuThreadStackSize;
    int32_t   spuThreadPriority;
    uint32_t  numOfSpus;
} CellVpostResource;

typedef struct {
    void      *memAddr           ATTRIBUTE_PRXPTR;
    uint32_t   memSize;
    CellSpurs *spurs             ATTRIBUTE_PRXPTR;
    uint8_t    priority[8];
    uint32_t   maxContention;
} CellVpostResourceEx;

typedef struct {
    uint32_t x, y, width, height;
} CellVpostWindow;

typedef struct {
    CellVpostExecType          execType;
    CellVpostScalerType        scalerType;
    CellVpostIpcType           ipcType;
    uint32_t                   inWidth, inHeight;
    CellVpostChromaPositionType inChromaPosType;
    CellVpostQuantRange        inQuantRange;
    CellVpostColorMatrix       inColorMatrix;
    CellVpostWindow            inWindow;
    uint32_t                   outWidth, outHeight;
    CellVpostWindow            outWindow;
    uint8_t                    outAlpha;
    uint64_t                   userData;
    uint32_t                   reserved1, reserved2;
} CellVpostCtrlParam;

typedef struct {
    uint32_t                   inWidth, inHeight;
    CellVpostPictureDepth      inDepth;
    CellVpostScanType          inScanType;
    CellVpostPictureFormatIn   inPicFmt;
    CellVpostChromaPositionType inChromaPosType;
    CellVpostPictureStructure  inPicStruct;
    CellVpostQuantRange        inQuantRange;
    CellVpostColorMatrix       inColorMatrix;
    uint32_t                   outWidth, outHeight;
    CellVpostPictureDepth      outDepth;
    CellVpostScanType          outScanType;
    CellVpostPictureFormatOut  outPicFmt;
    CellVpostChromaPositionType outChromaPosType;
    CellVpostPictureStructure  outPicStruct;
    CellVpostQuantRange        outQuantRange;
    CellVpostColorMatrix       outColorMatrix;
    uint64_t                   userData;
    uint32_t                   reserved1, reserved2;
} CellVpostPictureInfo;

/* ---- API (5 entry points) --------------------------------------- */

int32_t cellVpostQueryAttr(const CellVpostCfgParam *cfg, CellVpostAttr *attr);

int32_t cellVpostOpen(const CellVpostCfgParam *cfg, const CellVpostResource *res,
                       CellVpostHandle *handle);

int32_t cellVpostOpenEx(const CellVpostCfgParam *cfg, const CellVpostResourceEx *res,
                         CellVpostHandle *handle);

int32_t cellVpostClose(CellVpostHandle handle);

/* Process one picture: inPicBuff is the input picture, outPicBuff receives
 * the output picture, and picInfo (written by the call) describes it. */
int32_t cellVpostExec(CellVpostHandle handle, const void *inPicBuff,
                       const CellVpostCtrlParam *ctrlParam, void *outPicBuff,
                       CellVpostPictureInfo *picInfo);

#ifdef __cplusplus
}
#endif

#endif /* __PS3DK_CELL_VPOST_H__ */
