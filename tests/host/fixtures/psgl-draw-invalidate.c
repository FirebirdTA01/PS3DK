/* The two draw functions of sdk/libPSGL/src/psgl_context.c, cut out by the test, with stand-ins that
 * write down the order of what reaches the command buffer.  Before every draw command must stand the
 * command that makes the RSX forget the vertices it has fetched, with nothing between. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef unsigned int GLenum, GLuint;
typedef int GLint, GLsizei;
typedef void GLvoid;
#define GL_INVALID_ENUM 0x0500
#define GL_INVALID_VALUE 0x0501
#define GL_INVALID_OPERATION 0x0502
#define GL_TRIANGLES 4
#define GL_UNSIGNED_BYTE 0x1401
#define GL_UNSIGNED_SHORT 0x1403
#define GL_UNSIGNED_INT 0x1405
#define PSGL_MAX_GENERIC_ATTRIBS 16

typedef struct { int client; } PSGLvertexAttribState;
typedef struct { void *address; int mapped; uint32_t size, offset; uint8_t location; } PSGLbufferObject;
typedef struct {
    void *gcm;
    GLuint bound_element_array_buffer;
    int gl_attrib_routing;
    int gl_hw_to_location[PSGL_MAX_GENERIC_ATTRIBS];
    PSGLvertexAttribState gl_attribs[PSGL_MAX_GENERIC_ATTRIBS];
} PSGLcontext;
static struct { PSGLcontext *current_context; } g_psgl;

static char order[64];
static void wrote(char c) { size_t n = strlen(order); if (n + 1 < sizeof order) { order[n] = c; order[n + 1] = 0; } }
static int valid = 1, uploads = 1, errors;
static PSGLbufferObject indices_buffer;
static uint8_t index_bytes[64];

static void psgl_gl_error(GLenum e) { (void)e; errors++; }
static uint32_t psgl_gl_primitive(GLenum mode) { return mode == GL_TRIANGLES ? 5u : 0u; }
static uint8_t psgl_gl_index_type(GLenum type) { return type == GL_UNSIGNED_SHORT ? 1u : type == GL_UNSIGNED_INT ? 0u : 0xffu; }
static int psgl_validate_draw_state(PSGLcontext *c) { (void)c; return valid; }
static PSGLbufferObject *psgl_find_buffer(GLuint name) { return name ? &indices_buffer : 0; }
static uint32_t psgl_gl_client_element_size(const PSGLvertexAttribState *a) { return a->client ? 4u : 0u; }
static int psgl_gl_needs_float_conversion(const PSGLcontext *c, unsigned l) { (void)c; (void)l; return 0; }
static int psgl_emit_gl_vertex_arrays(PSGLcontext *c, uint64_t n) { (void)c; (void)n; wrote('U'); return uploads; }
static int psgl_emit_client_vertex_arrays(PSGLcontext *c, GLint f, GLsizei n) { (void)c; (void)f; (void)n; wrote('U'); return uploads; }
static void cellGcmSetInvalidateVertexCache(void *gcm) { (void)gcm; wrote('I'); }
static void cellGcmSetDrawArrays(void *gcm, uint32_t p, uint32_t f, uint32_t n) { (void)gcm; (void)p; (void)f; (void)n; wrote('D'); }
static void cellGcmSetDrawIndexArray(void *gcm, uint8_t p, uint32_t n, uint8_t t, uint8_t l, uint32_t o) { (void)gcm; (void)p; (void)n; (void)t; (void)l; (void)o; wrote('D'); }

#define psgl_use_gl_attrib_routing(c) ((c)->gl_attrib_routing)
#include "draw.h"

static int failures;
static void expect(const char *what, const char *want)
{
    if (strcmp(order, want)) { printf("FAIL %s: order '%s', expected '%s'\n", what, order, want); failures++; }
    else printf("ok %s: '%s'\n", what, order);
    order[0] = 0;
}

int main(void)
{
    static PSGLcontext context;
    static int gcm;
    context.gcm = &gcm;
    for (int i = 0; i < PSGL_MAX_GENERIC_ATTRIBS; i++) context.gl_hw_to_location[i] = -1;
    g_psgl.current_context = &context;
    indices_buffer.address = index_bytes; indices_buffer.size = sizeof index_bytes;

    psgl_context_draw_arrays(GL_TRIANGLES, 0, 3);                 expect("arrays", "UID");
    psgl_context_draw_arrays(GL_TRIANGLES, 0, 3);                 expect("arrays again, same memory", "UID");
    psgl_context_draw_arrays(GL_TRIANGLES, 0, 0);                 expect("arrays, nothing to draw", "");
    uploads = 0; psgl_context_draw_arrays(GL_TRIANGLES, 0, 3);    expect("arrays, upload failed", "U"); uploads = 1;
    valid = 0; psgl_context_draw_arrays(GL_TRIANGLES, 0, 3);      expect("arrays, state refused", ""); valid = 1;

    context.bound_element_array_buffer = 1;
    psgl_context_draw_elements(GL_TRIANGLES, 3, GL_UNSIGNED_SHORT, 0);   expect("elements, buffer objects only", "ID");
    psgl_context_draw_elements(GL_TRIANGLES, 3, GL_UNSIGNED_INT, 0);     expect("elements, 32-bit indices", "ID");
    context.gl_attrib_routing = 1;
    psgl_context_draw_elements(GL_TRIANGLES, 3, GL_UNSIGNED_SHORT, 0);   expect("elements, routed, no client array", "ID");
    context.gl_hw_to_location[2] = 0; context.gl_attribs[0].client = 1;
    psgl_context_draw_elements(GL_TRIANGLES, 3, GL_UNSIGNED_SHORT, 0);   expect("elements, client array uploaded", "UID");
    uploads = 0; psgl_context_draw_elements(GL_TRIANGLES, 3, GL_UNSIGNED_SHORT, 0); expect("elements, upload failed", "U"); uploads = 1;
    psgl_context_draw_elements(GL_TRIANGLES, 3, GL_UNSIGNED_BYTE, 0);    expect("elements, 8-bit indices", "");
    context.bound_element_array_buffer = 0; context.gl_attrib_routing = 0;
    psgl_context_draw_elements(GL_TRIANGLES, 3, GL_UNSIGNED_SHORT, 0);   expect("elements, no buffer", "");

    printf(failures ? "psgl-draw-invalidate: FAIL (%d)\n" : "psgl-draw-invalidate: PASS\n", failures);
    return failures != 0;
}
