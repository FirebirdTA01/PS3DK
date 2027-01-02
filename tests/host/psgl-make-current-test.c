/* Run the production bind, setters and emitters against one shared command
 * stream. The device and FBO use different heights to expose stale Y values. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef int GLint, GLsizei;
typedef struct {
    unsigned render_width, render_height, teardown_stage;
    struct {
        void *address, *scanout_address;
    } frames[2];
    void *depth_address;
} PSGLdevice;
typedef struct {
    void *address;
    uint16_t width, height;
} PSGLtextureObject;
typedef struct {
    PSGLdevice *device;
    void *gcm;
    unsigned drawable_initialized, raw_programs, dirty, bound_framebuffer, scissor_test_enabled;
    int viewport[4], scissor[4], gl_error;
    struct {
        unsigned color0, depth;
    } fbo_objects[1];
} PSGLcontext;
static PSGLdevice *g_psgl_teardown_pending;
static void (*psgl_teardown_test_hook)(int);
#define PSGL_MAX_FRAME_BUFFERS 2
#define psgl_context_wait_idle_bounded(ctx, why) 1
#define cellGcmSetDisplayBuffer(i, a, b, c, d) ((void)0)
#define cellGcmFlush(ctx) ((void)0)
#define cellGcmSetWaitFlip(ctx) ((void)0)
#define cellGcmResetFlipStatus() ((void)0)
static struct {
    PSGLcontext *current_context;
    PSGLdevice *current_device;
} g_psgl;
static struct {
    int v[4], s[4];
    float x, y, sx, sy;
    int vc, sc;
} fifo;
#define GL_TRUE 1
#define GLAPI
typedef int PSGLinitOptions;
static PSGLcontext *initial;
#define psgl_context_current() (g_psgl.current_context)
#define psgl_context_init_system(opt) ((void)opt, 1)
#define psgl_context_create() initial
#define PSGL_EXPORT
static void *fifo_ptr = &fifo;
#define CELL_GCM_CURRENT fifo_ptr
#define GL_INVALID_VALUE 0x501
static void psgl_gl_error(int code)
{
    g_psgl.current_context->gl_error = code;
}
static int psgl_fbo_find(PSGLcontext *c, unsigned f)
{
    (void)c;
    return f == 7 ? 0 : -1;
}
static PSGLtextureObject *psgl_get_texture(unsigned t)
{
    static PSGLtextureObject image = {&fifo, 512, 320};
    return t == 9 ? &image : NULL;
}
static void psgl_bind_render_target(PSGLcontext *c)
{
    (void)c;
}
static void cellGcmSetViewport(void *ctx, uint16_t x, uint16_t y, uint16_t w, uint16_t h, float lo,
                               float hi, float *scale, float *offset)
{
    if (ctx != &fifo || lo != 0 || hi != 1)
        return;
    fifo.v[0] = x;
    fifo.v[1] = y;
    fifo.v[2] = w;
    fifo.v[3] = h;
    fifo.x = offset[0];
    fifo.y = offset[1];
    fifo.sx = scale[0];
    fifo.sy = scale[1];
    fifo.vc++;
}
static void cellGcmSetScissor(void *ctx, uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{
    if (ctx != &fifo)
        return;
    fifo.s[0] = x;
    fifo.s[1] = y;
    fifo.s[2] = w;
    fifo.s[3] = h;
    fifo.sc++;
}
#include "production.h"
static int n, bad;
static void check(int ok, const char *name, const char *what)
{
    n++;
    if (!ok) {
        bad++;
        printf("FAIL %s %s\n", name, what);
    }
}
static int same(int *x, const int *y)
{
    return !memcmp(x, y, sizeof(int) * 4);
}
static void check_bind(const char *name, PSGLcontext *c, PSGLdevice *d, const int *v, const int *s,
                       const int *clip)
{
    int y = (c->bound_framebuffer ? 320 : (int)d->render_height) - v[1] - v[3];
    int command[] = {v[0], y, v[2], v[3]};
    memset(&fifo, 0, sizeof fifo);
    psglMakeCurrent(c, d);
    check(g_psgl.current_context == c && c->device == d && fifo.vc == 1 && fifo.sc == 1, name,
          "bind and emit");
    check(same(c->viewport, v), name, "logical viewport");
    check(same(c->scissor, s), name, "logical scissor");
    check(same(fifo.v, command), name, "viewport command");
    check(fifo.x == v[0] + v[2] * .5f && fifo.y == y + v[3] * .5f && fifo.sx == v[2] * .5f &&
              fifo.sy == v[3] * -.5f,
          name, "transform");
    check(same(fifo.s, clip), name, "scissor command");
}
static void set_rectangles(PSGLcontext *c, const int *v, const int *s)
{
    c->scissor_test_enabled = 1;
    psgl_context_set_viewport(v[0], v[1], v[2], v[3]);
    psgl_context_set_scissor(s[0], s[1], s[2], s[3]);
    psgl_emit_scissor(c);
}
int main(void)
{
    PSGLdevice d = {.render_width = 640, .render_height = 480},
               e = {.render_width = 800, .render_height = 600};
    PSGLcontext a = {0}, b = {0};
    int full[] = {0, 0, 640, 480}, v[] = {10, 20, 100, 80}, s[] = {-7, 11, 40, 32},
        sc[] = {0, 437, 33, 32};
    int u[] = {21, 31, 72, 50}, r[] = {111, 51, 28, 18}, rc[] = {111, 411, 28, 18};
    initial = &a;
    psglInit(NULL);
    check(!fifo.vc && !fifo.sc, "no device", "no emission");
    /* Even with a command buffer, there is no target until the first bind. */
    fputs("Checking glViewport before the first device\n", stderr);
    glViewport(10, 20, 100, 80);
    glScissor(-7, 11, 40, 32);
    check(a.dirty & PSGL_DIRTY_VIEWPORT, "pending", "viewport stays dirty");
    check(same(a.viewport, v) && same(a.scissor, s), "pending", "state");
    check(!fifo.vc && !fifo.sc, "pending", "no commands");
    check_bind("first A", &a, &d, full, full, full);
    set_rectangles(&a, v, s);
    check(same(fifo.v, (int[]){10, 380, 100, 80}) && same(fifo.s, sc), "set A", "control");
    check_bind("repeat A", &a, &d, v, s, sc);
    set_rectangles(&a, v, s);
    check_bind("first B", &b, &d, full, full, full);
    set_rectangles(&b, u, r);
    check(same(fifo.v, (int[]){21, 399, 72, 50}) && same(fifo.s, rc), "set B", "control");
    check_bind("restore A", &a, &d, v, s, sc);
    check_bind("restore B", &b, &d, u, r, rc);
    set_rectangles(&b, u, r);
    psglMakeCurrent(NULL, NULL);
    check_bind("reattach B", &b, &d, u, r, rc);
    psglMakeCurrent(&a, &d);
    set_rectangles(&a, v, s);
    a.bound_framebuffer = 7;
    a.fbo_objects[0].color0 = 9;
    check_bind("FBO A", &a, &d, v, s, (int[]){0, 277, 33, 32});
    a.bound_framebuffer = 0;
    set_rectangles(&a, v, s);
    check(psgl_device_destroy(&d) && d.teardown_stage == 2 && !g_psgl.current_context, "destroy",
          "device detached");
    check_bind("new device A", &a, &e, v, s, (int[]){0, 557, 33, 32});
    set_rectangles(&a, (int[]){4, 7, 0, 0}, s);
    a.scissor_test_enabled = 0;
    check_bind("zero viewport", &a, &e, (int[]){4, 7, 0, 0}, s, (int[]){0, 0, 800, 600});
    printf("%d tests, %d passed, %d failed\n", n, n - bad, bad);
    return bad != 0;
}
