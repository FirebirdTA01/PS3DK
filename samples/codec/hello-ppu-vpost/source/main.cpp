/*
 * hello-ppu-vpost — cellVpost Post-Processing validation test.
 * QueryAttr → Open → Exec → Close: converts one 1920x1080 YUV 4:2:0 picture
 * (white left half, black right half) to RGBA and checks the pixels.
 */
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <malloc.h>
#include <sys/process.h>
#include <cell/error.h>
#include <cell/sysmodule.h>
#include <cell/vpost.h>
SYS_PROCESS_PARAM(1001, 0x10000);

static const uint32_t W = 1920, H = 1080;
static const uint8_t ALPHA = 0x5a;

static bool near(int value, int want) { return value >= want - 3 && value <= want + 3; }

static bool convert_one_frame(CellVpostHandle h) {
    uint8_t *yuv = (uint8_t*)memalign(128, W * H * 3 / 2);
    uint8_t *rgba = (uint8_t*)memalign(128, W * H * 4);
    bool ok = false;
    if (yuv && rgba) {
        for (uint32_t y = 0; y < H; y++) {
            memset(yuv + y * W, 235, W / 2);            /* broadcast-range white */
            memset(yuv + y * W + W / 2, 16, W / 2);     /* broadcast-range black */
        }
        memset(yuv + W * H, 128, W * H / 2);            /* no colour */
        memset(rgba, 0x77, W * H * 4);

        CellVpostCtrlParam ctrl = {};
        ctrl.execType = CELL_VPOST_EXEC_TYPE_PFRM_PFRM;
        ctrl.scalerType = CELL_VPOST_SCALER_TYPE_BILINEAR;
        ctrl.ipcType = CELL_VPOST_IPC_TYPE_DOUBLING;
        ctrl.inWidth = W; ctrl.inHeight = H;
        ctrl.inChromaPosType = CELL_VPOST_CHROMA_POS_TYPE_A;
        ctrl.inQuantRange = CELL_VPOST_QUANT_RANGE_BROADCAST;
        ctrl.inColorMatrix = CELL_VPOST_COLOR_MATRIX_BT709;
        ctrl.inWindow.width = W; ctrl.inWindow.height = H;
        ctrl.outWidth = W; ctrl.outHeight = H;
        ctrl.outWindow.width = W; ctrl.outWindow.height = H;
        ctrl.outAlpha = ALPHA;
        ctrl.userData = 0x1234;

        CellVpostPictureInfo info = {};
        int32_t rc = cellVpostExec(h, yuv, &ctrl, rgba, &info);
        const uint8_t *l = rgba + (H / 2 * W + W / 4) * 4;
        const uint8_t *r = rgba + (H / 2 * W + W * 3 / 4) * 4;
        printf("[hello-ppu-vpost] Exec = %08x, out %ux%u, userData %x\n", (unsigned)rc,
               (unsigned)info.outWidth, (unsigned)info.outHeight, (unsigned)info.userData);
        printf("[hello-ppu-vpost] left %02x%02x%02x%02x right %02x%02x%02x%02x\n",
               l[0], l[1], l[2], l[3], r[0], r[1], r[2], r[3]);
        ok = rc == CELL_OK && info.outWidth == W && info.outHeight == H && info.userData == 0x1234;
        for (int c = 0; c < 3; c++)
            ok = ok && near(l[c], 255) && near(r[c], 0);
        ok = ok && l[3] == ALPHA && r[3] == ALPHA;
    }
    free(yuv);
    free(rgba);
    return ok;
}

int main(void) {
    int32_t rc;
    printf("[hello-ppu-vpost] starting\n");
    rc = cellSysmoduleLoadModule(CELL_SYSMODULE_VPOST);
    printf("[hello-ppu-vpost] LoadModule = %08x\n", (unsigned)rc);
    if (rc != CELL_OK && rc != CELL_SYSMODULE_LOADED) return 1;
    CellVpostCfgParam cfg = {0};
    cfg.inMaxWidth = 1920; cfg.inMaxHeight = 1080;
    cfg.inDepth = CELL_VPOST_PIC_DEPTH_8;
    cfg.inPicFmt = CELL_VPOST_PIC_FMT_IN_YUV420_PLANAR;
    cfg.outMaxWidth = 1920; cfg.outMaxHeight = 1080;
    cfg.outDepth = CELL_VPOST_PIC_DEPTH_8;
    cfg.outPicFmt = CELL_VPOST_PIC_FMT_OUT_RGBA_ILV;
    CellVpostAttr attr = {};
    rc = cellVpostQueryAttr(&cfg, &attr);
    printf("[hello-ppu-vpost] QueryAttr = %08x, mem=%u\n", (unsigned)rc, attr.memSize);
    if (rc != CELL_OK || attr.memSize == 0) return 1;
    uint8_t *mem = (uint8_t*)memalign(128, attr.memSize);
    if (!mem) { puts("[hello-ppu-vpost] FAIL work allocation"); return 1; }
    CellVpostResource res = {};
    res.memAddr = mem; res.memSize = attr.memSize;
    res.ppuThreadPriority = 1000; res.ppuThreadStackSize = 0x4000;
    res.spuThreadPriority = 200; res.numOfSpus = 1;
    CellVpostHandle h = 0;
    rc = cellVpostOpen(&cfg, &res, &h);
    printf("[hello-ppu-vpost] Open = %08x, h=%08x\n", (unsigned)rc, h);
    bool ok = rc == CELL_OK;
    if (ok) {
        bool frame_ok = convert_one_frame(h);
        rc = cellVpostClose(h);
        printf("[hello-ppu-vpost] Close = %08x\n", (unsigned)rc);
        ok = frame_ok && rc == CELL_OK;
    }
    free(mem);
    printf("[hello-ppu-vpost] %s: one frame converted\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
