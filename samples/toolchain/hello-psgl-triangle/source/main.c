#include <Cg/cgGL.h>
#include <GLES/gl.h>
#include <PSGL/psgl.h>
#include <ppu-lv2.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/process.h>
#include <sys/timer.h>

#include "../../psgl-common/psgl_sample_quit.h"
#include "../../psgl-common/psgl_sample_tmpfile.h"

#include "fpshader_fpo.h"
#include "vpshader_vpo.h"

SYS_PROCESS_PARAM(1001, 0x100000);

#define NAME "hello-psgl-triangle"

typedef struct Vertex {
    float position[3];
} Vertex;

static const Vertex k_vertices[3] = {
    {{-0.65f, -0.55f, 0.0f}},
    {{ 0.65f, -0.55f, 0.0f}},
    {{ 0.00f,  0.65f, 0.0f}}
};

int main(void)
{
    PSGLinitOptions options = {0};
    PSGLdevice *device = NULL;
    PSGLcontext *gl_context = NULL;
    CGcontext cg_context = NULL;
    CGprogram vp = NULL;
    CGprogram fp = NULL;
    CGparameter mvp_param = NULL;
    CGparameter color_param = NULL;
    GLuint vbo = 0u;
    char vp_path[64] = "";
    char fp_path[64] = "";
    int psgl_initialized = 0;
    int quit_begun = 0;
    int exit_code = 1;
    const float identity[16] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f
    };
    const float color[4] = {0.0f, 1.0f, 0.0f, 1.0f};

    int ok_vp = psgl_sample_tmpfile_create(&psgl_sample_lv2_fs, NAME, "vpo",
                                           vpshader_vpo, vpshader_vpo_size,
                                           vp_path, sizeof vp_path);
    int ok_fp = ok_vp && psgl_sample_tmpfile_create(&psgl_sample_lv2_fs, NAME, "fpo",
                                                    fpshader_fpo, fpshader_fpo_size,
                                                    fp_path, sizeof fp_path);
    if (!ok_vp || !ok_fp) {
        printf(NAME ": shader write failed\n");
        goto out;
    }

    psglInit(&options);
    psgl_initialized = 1;
    device = psglCreateDeviceAuto(0, 0, 0);
    gl_context = psglGetCurrentContext();
    if (!gl_context) gl_context = psglCreateContext();
    if (!device || !gl_context) {
        printf(NAME ": PSGL init failed\n");
        goto out;
    }
    psglMakeCurrent(gl_context, device);

    cg_context = cgCreateContext();
    if (cg_context) {
        vp = cgCreateProgramFromFile(cg_context, CG_BINARY, vp_path,
                                     CG_PROFILE_SCE_VP_RSX, NULL, NULL);
        fp = cgCreateProgramFromFile(cg_context, CG_BINARY, fp_path,
                                     CG_PROFILE_SCE_FP_RSX, NULL, NULL);
        mvp_param = cgGetNamedParameter(vp, "modelViewProj");
        color_param = cgGetNamedParameter(fp, "solidColor");
    }
    if (!cg_context || !vp || !fp || !mvp_param || !color_param) {
        printf(NAME ": Cg setup failed err=%d\n",
               (int)cgGetError());
        goto out;
    }

    cgGLLoadProgram(vp);
    cgGLLoadProgram(fp);
    cgGLEnableProfile(CG_PROFILE_SCE_VP_RSX);
    cgGLEnableProfile(CG_PROFILE_SCE_FP_RSX);
    cgGLBindProgram(vp);
    cgGLBindProgram(fp);
    cgGLSetMatrixParameterfr(mvp_param, identity);
    cgGLSetParameter4fv(color_param, color);

    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(k_vertices), k_vertices,
                 GL_STATIC_DRAW);
    glVertexPointer(3, GL_FLOAT, sizeof(Vertex), (const void *)0);
    glEnableClientState(GL_VERTEX_ARRAY);

    psgl_sample_viewport(device);
    glClearColor(0.02f, 0.08f, 0.18f, 1.0f);
    printf(NAME ": ready\n");
    exit_code = psgl_sample_quit_begin(NAME);
    quit_begun = 1;
    for (int i = 0; i < 900 && exit_code == 0; i++) {
        int quit = psgl_sample_quit_poll(NAME);
        if (quit < 0) { exit_code = 1; break; }
        if (quit > 0) break;
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        psglSwap();
        sys_timer_usleep(16000);
    }

out:
    if (quit_begun) psgl_sample_quit_end();
    if (cg_context) cgDestroyContext(cg_context);
    if (psgl_initialized) psglExit();
    int removed_vp = psgl_sample_tmpfile_remove(&psgl_sample_lv2_fs, vp_path);
    int removed_fp = psgl_sample_tmpfile_remove(&psgl_sample_lv2_fs, fp_path);
    if (!removed_vp || !removed_fp) {
        printf(NAME ": removing a shader file failed\n");
        exit_code = 1;
    }
    if (quit_begun) {
        printf(NAME ": %s\n", psgl_sample_quit_outcome(exit_code));
    }
    return exit_code;
}
