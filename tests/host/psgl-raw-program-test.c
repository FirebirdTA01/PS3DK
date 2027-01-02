/* Capture the last pair selected before an actual draw. Use tags as host
 * substitutes for GCM method numbers and the unmanaged GPU boundary. */
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned GLuint, GLenum, CGprofile;
typedef int GLint, GLsizei;
typedef struct {
    unsigned loaded;
} PSGLcgProgram;
typedef PSGLcgProgram *CGprogram;
typedef struct {
    unsigned current_frame, frame_count, flip_pending, flip_target_frame, submitted_flips,
        teardown_stage, render_width, render_height;
} PSGLdevice;
typedef struct {
    int enabled, size, type;
    unsigned buffer_name, buffer_offset;
} Slot;
typedef Slot PSGLvertexAttribState;
typedef struct {
    int texture_2d_enabled, texture_2d;
} Texture;
typedef struct {
    int address;
} PSGLtextureObject;
typedef struct {
    PSGLcgProgram vp, fp;
} PSGLffpTexProgram;
typedef void GLvoid;
typedef struct {
    void *address;
    unsigned mapped, size, offset, location;
} PSGLbufferObject;
typedef struct {
    void *gcm;
    PSGLdevice *device;
    int viewport[4], scissor[4];
    unsigned drawable_initialized;
    unsigned blend_enabled, depth_test_enabled, stencil_test_enabled, alpha_test_enabled;
    unsigned cull_face_enabled, color_mask[4], depth_mask;
    unsigned raw_programs, gl_attrib_routing, bound_element_array_buffer;
    int gl_hw_to_location[16], retire_vertex_arrays;
    Slot gl_attribs[16], generic_attribs[16];
    unsigned dirty, ffp_installed_mask, lighting_enabled, fog_enabled;
    Slot attribs[16], lights[8];
    Texture textures[4];
    CGprogram bound_vertex_program, bound_fragment_program;
} PSGLcontext;
static PSGLdevice device;
static PSGLcontext context;
static struct {
    PSGLcontext *current_context;
    PSGLdevice *current_device;
    unsigned last_flip_time, raw_installed;
} g_psgl = {&context, &device, 0};
typedef struct {
    unsigned instructionCount, instructionSlot, registerCount, attributeInputMask;
} CellCgbVertexProgramConfiguration;
typedef struct {
    unsigned offset, attributeInputMask, texCoordsInputMask, texCoords2D;
} CellCgbFragmentProgramConfiguration;
enum {
    CG_PROFILE_SCE_VP_RSX = 1,
    CG_PROFILE_VPRSX,
    CG_PROFILE_VP40,
    CG_PROFILE_ARBVP1,
    CG_PROFILE_VP30,
    CG_PROFILE_VP20,
    CG_PROFILE_SCE_FP_RSX,
    CG_PROFILE_FPRSX,
    CG_PROFILE_FP40,
    CG_PROFILE_ARBFP1,
    CG_PROFILE_FP30,
    CG_PROFILE_FP20
};
enum {
    PSGL_ATTRIB_VERTEX = 0,
    PSGL_ATTRIB_NORMAL = 2,
    PSGL_MAX_LIGHTS = 8,
    GCM_LOCATION_RSX = 0,
    GCM_LOCATION_CELL = 1
};
enum {
    NV40TCL_VP_UPLOAD_FROM_ID = 1,
    NV40TCL_VP_ATTRIB_EN,
    NV40TCL_TRANSFORM_TIMEOUT,
    NV40TCL_FP_ADDRESS,
    NV40TCL_VP_RESULT_EN,
    NV40TCL_FP_CONTROL,
    MANAGED_V,
    MANAGED_F
};
#define NV40TCL_VP_UPLOAD_INST(i) 20
#define NV40TCL_TEX_COORD_CONTROL(i) 21
#define PS3TC_GCM_METHOD(m, n) ((m) | ((n) << 16))
#define PSGL_EXPORT
#define psgl_context_current() (g_psgl.current_context)
#define psgl_bootstrap_fp_control(c) 0x100u
static unsigned psgl_ffp_program_installs, g_psgl_ffp_tex_refusal_reported;
static PSGLcgProgram g_psgl_ffp_posonly_vp = {1}, g_psgl_ffp_posonly_fp = {1},
                     g_psgl_ffp_lit_vp = {2}, g_psgl_ffp_lit_fp = {2};
static uint32_t commands[2048];
static unsigned error, available, used, cursor, draws, failed, checks;
static char vertex, fragment;
static uint32_t *ps3tc_gcm_reserve(void *gcm, unsigned n)
{
    if (n > available)
        return NULL;
    available -= n;
    uint32_t *p = commands + used;
    if (gcm != commands || (used += n) > 2048)
        abort();
    return p;
}
static int managed(PSGLcontext *c, CGprogram p, unsigned stage)
{
    if (p) {
        uint32_t *w = ps3tc_gcm_reserve(c->gcm, 2);
        w[0] = PS3TC_GCM_METHOD(stage, 1);
        w[1] = p->loaded;
    }
    return 1;
}
static void consume(void)
{
    while (cursor < used) {
        uint32_t cmd = commands[cursor++];
        unsigned count = cmd >> 16;
        if (!count || cursor + count > used)
            abort();
        switch (cmd & 65535) {
        case NV40TCL_VP_UPLOAD_FROM_ID:
            vertex = 'R';
            break;
        case NV40TCL_FP_ADDRESS:
            fragment = 'R';
            break;
        case MANAGED_V:
            vertex = commands[cursor] == 3 ? 'C' : 'F';
            break;
        case MANAGED_F:
            fragment = commands[cursor] == 3 ? 'C' : 'F';
            break;
        }
        cursor += count;
    }
}
#define psgl_emit_vertex_program(c, p) managed(c, p, MANAGED_V)
#define psgl_emit_fragment_program(c, p) managed(c, p, MANAGED_F)
#define CELL_GCM_CURRENT commands
enum {
    GL_INVALID_ENUM = 1,
    GL_INVALID_VALUE,
    GL_INVALID_OPERATION,
    GL_OUT_OF_MEMORY,
    GL_UNSIGNED_SHORT,
    GL_UNSIGNED_BYTE,
    PSGL_MAX_GENERIC_ATTRIBS = 16
};
static PSGLbufferObject indices_buffer = {commands, 0, sizeof commands, 0, 0};
#define psgl_gl_index_type(t) 1
#define psgl_find_buffer(n) (&indices_buffer)
#define psgl_gl_needs_float_conversion(c, l) 0
#define psgl_gl_client_element_size(a) 0
#define psgl_emit_gl_vertex_arrays(c, n) 1
#define cellGcmSetDrawIndexArray(c, p, n, t, l, o) (consume(), draws++)
#define psgl_gl_error(e) (error = (e))
#define psgl_gl_primitive(m) (m)
#define psgl_emit_client_vertex_arrays(c, f, n) 1
#define cellGcmSetInvalidateVertexCache(c) ((void)0)
#define cellGcmSetDrawArrays(c, p, f, n) (consume(), draws++)
#define psgl_cg_program(p) (p)
#define psgl_validate_sampler_units(c) 1
#define psgl_get_texture(x) NULL
#define psgl_ffp_tex_program(x) NULL
#define psgl_ffp_init_lit_bootstrap() 1
#define psgl_ffp_init_posonly() 1
#define psgl_ffp_update_texenv(c, e) 0
#define psgl_ffp_update_matrices(c, v) ((void)0)
#define psgl_ffp_update_lighting(c, f) ((void)0)
#define psgl_emit_textures(c) 1
#define psgl_emit_current_attribs(c) ((void)0)
enum { GL_FALSE, GL_TRUE, CELL_GCM_VERTEX_UB256, PSGL_MAX_VERTEX_ATTRIBS = 7 };
static unsigned slots[16];
#define psgl_attrib_hw_index(i) (i)
#define psgl_gl_vertex_type(t) 1
#define psgl_gl_routed_vertex_type(c, l) 1
#define cellGcmSetVertexData4f(c, hw, v) ((void)0)
#define cellGcmSetVertexDataArray(c, hw, f, stride, size, type, loc, offset) (slots[hw] = (offset))
#define psgl_emit_viewport(c) ((void)0)
#define psgl_emit_scissor(c) ((void)0)
/* Record the state emitted by draw validation on the shared FIFO. The
 * numeric enum translations and unrelated methods are outside this test. */
static unsigned blend_sends, blend, depth, stencil, alpha, emitted_cull, color_mask;
enum {
    CELL_GCM_COLOR_MASK_R = 1, CELL_GCM_COLOR_MASK_G = 2,
    CELL_GCM_COLOR_MASK_B = 4, CELL_GCM_COLOR_MASK_A = 8
};
#define psgl_bool(x) (!!(x))
#define psgl_translate_blend_factor(x, out) (*(out) = 0, 1)
#define psgl_translate_blend_equation(x, out) (*(out) = 0, 1)
#define psgl_translate_compare(x, out) (*(out) = 0, 1)
#define psgl_translate_stencil_op(x, out) (*(out) = 0, 1)
#define psgl_translate_cull_face(x, out) (*(out) = 0, 1)
#define psgl_translate_front_face(x, out) (*(out) = 0, 1)
#define psgl_translate_logic_op(x, out) (*(out) = 0, 1)
#define psgl_float_to_unorm8(x) 0
#define cellGcmSetBlendEnable(c, x) (++blend_sends, blend = (x))
#define cellGcmSetDepthTestEnable(c, x) (depth = (x))
#define cellGcmSetStencilTestEnable(c, x) (stencil = (x))
#define cellGcmSetAlphaTestEnable(c, x) (alpha = (x))
#define cellGcmSetCullFaceEnable(c, x) (emitted_cull = (x))
#define cellGcmSetColorMask(c, x) (color_mask = (x))
#define cellGcmSetBlendFunc(...) ((void)0)
#define cellGcmSetBlendEquation(...) ((void)0)
#define cellGcmSetDepthFunc(...) ((void)0)
#define cellGcmSetDepthMask(...) ((void)0)
#define cellGcmSetStencilFunc(...) ((void)0)
#define cellGcmSetStencilMask(...) ((void)0)
#define cellGcmSetStencilOp(...) ((void)0)
#define cellGcmSetAlphaFunc(...) ((void)0)
#define cellGcmSetCullFace(...) ((void)0)
#define cellGcmSetFrontFace(...) ((void)0)
#define cellGcmSetDitherEnable(...) ((void)0)
#define cellGcmSetLogicOpEnable(...) ((void)0)
#define cellGcmSetLogicOp(...) ((void)0)
#define cellGcmSetPolygonOffsetFillEnable(...) ((void)0)
#define cellGcmSetPolygonOffset(...) ((void)0)
#define psgl_bind_render_target(c) ((void)0)
#define psgl_resolve_frame_for_display(c) ((void)0)
#define cellGcmSetFlip(c, i) 0
#define sys_timer_usleep(t) abort()
#define cellGcmFlush(c) ((void)0)
#define psgl_ppu_too_far_ahead(d) 0
#define psglGetSystemTime() 0
#define cellGcmSetWaitLabel(c, i, v) ((void)0)
#define cellGcmSetWriteCommandLabel(c, i, v) ((void)0)
#define psgl_context_set_gl_sampler_routing(p, a, b) ((void)0)
#include "production.h"

static void fresh(void)
{
    memset(&context, 0, sizeof context);
    g_psgl.current_context = &context;
    g_psgl.current_device = &device;
    g_psgl.raw_installed = 0;
    available = 2048;
    error = 0;
    context.gcm = commands;
    context.dirty = PSGL_DIRTY_ALL;
    context.attribs[PSGL_ATTRIB_VERTEX].enabled = 1;
    device.frame_count = 2;
    used = cursor = draws = psgl_ffp_program_installs = 0;
    vertex = fragment = '-';
}
static void upload_vertex(void)
{
    CellCgbVertexProgramConfiguration vp = {1, 0, 32, 1};
    uint32_t code[4] = {0};
    psglSetVertexProgramConfiguration(&vp, code);
}
static void upload_fragment(void)
{
    CellCgbFragmentProgramConfiguration fp = {0x4000, 1, 5, 1};
    psglSetFragmentProgramConfigurationMemoryLocation(&fp, true);
}
static void raw(void)
{
    upload_vertex();
    upload_fragment();
    consume();
    if (vertex != 'R' || fragment != 'R')
        abort();
}
static void check(int ok, const char *name)
{
    ++checks;
    if (!ok) {
        ++failed;
        printf("FAIL %s (selected %c%c, error %u)\n", name, vertex, fragment, error);
    }
}
/* R = raw, F = fixed function, C = Cg. Check at submission, including
 * changeovers where the previous pair is still resident on the GPU. */
static void draw(const char *name, const char *want)
{
    unsigned prior = draws;
    error = 0;
    psgl_context_draw_arrays(4, 0, 3);
    check(want ? draws == prior + 1 && !error && vertex == want[0] && fragment == want[1]
               : draws == prior && error == GL_INVALID_OPERATION,
          name);
}
static void check_switches(void)
{
    fresh();
    PSGLcontext other = context;
    context.blend_enabled = context.depth_test_enabled = context.stencil_test_enabled = 1;
    context.alpha_test_enabled = context.cull_face_enabled = 1;
    for (int i = 0; i < 4; ++i)
        other.color_mask[i] = 1;
    PSGLcontext *sequence[] = {&context, &other, &context, &other};
    for (unsigned i = 0; i < 4; ++i) {
        unsigned enabled = sequence[i] == &context;
        psgl_context_make_current(sequence[i], &device);
        draw(enabled ? "draw A" : "draw B", "FF");
        check(blend == enabled, "context blend");
        check(depth == enabled, "context depth");
        check(stencil == enabled, "context stencil");
        check(alpha == enabled, "context alpha");
        check(emitted_cull == enabled, "context cull");
        check(color_mask == (enabled ? 0u : 15u), "context color mask");
    }
    unsigned prior = blend_sends;
    psgl_context_make_current(&other, &device);
    draw("repeat B", "FF");
    check(blend_sends == prior, "repeat B skips redundant blend commands");
}

int main(void)
{
    PSGLcgProgram cg = {3};
    PSGLcontext other = {0};
    fresh();
    raw();
    draw("raw first draw", "RR");
    psgl_context_swap();
    draw("raw after swap", "RR");
    psglInvalidateStates(PSGL_VALIDATE_VIEWPORT | PSGL_VALIDATE_VERTEX_CONSTANTS);
    context.lighting_enabled = 1;
    context.attribs[PSGL_ATTRIB_NORMAL].enabled = 1;
    context.dirty |= PSGL_DIRTY_CG;
    draw("raw after lighting and unrelated invalidation", "RR");
    check(!psgl_ffp_program_installs, "no fixed installs for raw pair");
    psgl_context_swap();
    unsigned prior = draws;
    psgl_context_draw_elements(4, 3, GL_UNSIGNED_SHORT, NULL);
    check(draws == prior + 1 && vertex == 'R' && fragment == 'R', "indexed raw after swap");

    fresh();
    draw("fixed first", "FF");
    raw();
    draw("mixed raw", "RR");
    psglInvalidateStates(PSGL_VALIDATE_ALL);
    draw("mixed explicit invalidate", "FF");
    psgl_context_swap();
    draw("fixed after swap", "FF");

    fresh();
    upload_vertex();
    draw("raw vertex alone", "RF");
    upload_fragment();
    psglInvalidateStates(PSGL_VALIDATE_VERTEX_PROGRAM);
    draw("return vertex", "FR");
    psglInvalidateStates(PSGL_VALIDATE_FFX_FRAGMENT_PROGRAM);
    draw("return FFX fragment", "FF");
    fresh();
    upload_fragment();
    draw("raw fragment alone", "FR");
    upload_vertex();
    psglInvalidateStates(PSGL_VALIDATE_FRAGMENT_PROGRAM);
    draw("return fragment", "RF");
    psglInvalidateStates(PSGL_VALIDATE_FFX_VERTEX_PROGRAM);
    draw("return FFX vertex", "FF");
    context.fog_enabled = 1;
    upload_vertex();
    draw("missing managed fragment", NULL);
    context.fog_enabled = 0;
    draw("available again", "RF");

    fresh();
    raw();
    psgl_context_bind_cg_program(&cg, CG_PROFILE_SCE_VP_RSX);
    draw("incomplete Cg cannot inherit raw fragment", NULL);
    psgl_context_bind_cg_program(&cg, CG_PROFILE_SCE_FP_RSX);
    draw("raw then bind Cg", "CC");
    upload_fragment();
    psgl_context_swap();
    draw("raw over bound Cg", "CR");
    upload_vertex();
    draw("raw over both Cg", "RR");
    psgl_context_bind_cg_program(&cg, CG_PROFILE_SCE_FP_RSX);
    draw("one Cg rebind returns both", "CC");
    psgl_context_bind_cg_program(NULL, CG_PROFILE_SCE_VP_RSX);
    psgl_context_bind_cg_program(NULL, CG_PROFILE_SCE_FP_RSX);
    draw("unbind both Cg", "FF");
    raw();
    psgl_context_bind_cg_program(NULL, CG_PROFILE_SCE_VP_RSX);
    draw("one Cg unbind returns both", "FF");

    fresh();
    /* GLSL maps location 2 to hardware 5. The raw VP reads hardware 0. */
    int8_t mapping[16];
    memset(mapping, -1, sizeof mapping);
    mapping[5] = 2;
    context.gl_attribs[2] = (Slot){1, 3, 0, 1, 40};
    context.attribs[0] = (Slot){1, 3, 0, 1, 12};
    psgl_context_bind_cg_program(&cg, CG_PROFILE_SCE_VP_RSX);
    psgl_context_bind_cg_program(&cg, CG_PROFILE_SCE_FP_RSX);
    psgl_context_set_gl_attrib_routing(mapping);
    draw("GLSL before raw", "CC");
    check(slots[5] == 40 && slots[0] == 0, "GLSL routed");
    upload_fragment();
    draw("GLSL vertex with raw fragment", "CR");
    check(slots[5] == 40 && slots[0] == 0, "fragment leaves routing alone");
    upload_vertex();
    draw("raw over GLSL", "RR");
    check(slots[5] == 0 && slots[0] == 12, "raw vertex uses plain slots");
    psglInvalidateStates(PSGL_VALIDATE_VERTEX_PROGRAM);
    draw("restored GLSL vertex", "CR");
    check(slots[5] == 40 && slots[0] == 0, "GLSL routing restored");

    fresh();
    draw("warm cache", "FF");
    unsigned before = used;
    available = 4;
    upload_vertex();
    upload_fragment();
    check(used == before, "short FIFO cannot partially install a shader");
    available = 1024;
    draw("failed uploads leave fixed pair", "FF");
    raw();
    psgl_context_reset_current();
    draw("reset", "FF");
    other.attribs[PSGL_ATTRIB_VERTEX].enabled = 1;
    psgl_context_make_current(&other, &device);
    draw("second context fixed", "FF");
    psgl_context_make_current(&context, &device);
    raw();
    psgl_context_make_current(&context, &device);
    draw("same context", "RR");
    psgl_context_make_current(&other, &device);
    draw("second context restores cached fixed pair", "FF");
    psgl_context_make_current(&context, &device);
    draw("return after switch", "FF");
    raw();
    psgl_context_unbind_current();
    psgl_context_make_current(&context, &device);
    draw("return after unbind", "FF");
    check_switches();
    printf("%u tests, %u passed, %u failed\n", checks, checks - failed, failed);
    return failed != 0;
}
