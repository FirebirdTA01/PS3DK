/* hello-edge-anim - a figure that walks, runs and waves, blended on an SPU
 * (libedgeanim).
 *
 * The program writes a skeleton of 17 joints and three animations, in the three
 * forms that the library reads.  For each figure the SPU evaluates animations,
 * blends them with a tree and makes world matrices of the pose.
 *
 * The first part is a test: poses of the SPU against the same calculation on the
 * PPU, joint by joint, and against the functions that the animations were made of.
 * One tree needs more poses than the local store has, so that some go to main
 * memory.  Then two figures move on the screen for some seconds, the right one
 * mirrored.
 *
 * Expected: "hello-edge-anim: PASS", then two figures of boxes that change from a
 * walk to a run and back, and wave: the left one with one arm, the right one with
 * the other. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

#include <cell/gcm.h>
#include <cell/sysutil.h>
#include <Cg/cg.h>
#include <edge/anim/edgeanim_ppu.h>
#include <sys/process.h>
#include <sys/spu_image.h>
#include <sys/spu_initialize.h>
#include <sys/spu_thread.h>
#include <sys/spu_thread_group.h>
#include <sys/sys_time.h>
#include <sys/timer.h>
#include <sysutil/video.h>

#include "../../../gcm/common/gcm_host_buffer.h"
#include "anim_file.h"
#include "job.h"
#include "light_f_fpo.h"
#include "light_v_vpo.h"
#include "spu_anim_bin.h"

SYS_PROCESS_PARAM(1001, 0x10000);

enum { HOST = 4 << 20, COMMANDS = 1 << 20, FRAMES = 600, LAST = 30, RATE = 30 };
enum Motion { WALK, RUN, WAVE, MOTIONS };
enum Form { SMALL, RAW, PACKED, FORMS };
static const char *const form_name[FORMS] = { "48 bits", "floats", "packed" };

struct Quaternion { float x, y, z, w; };
struct Matrix { float m[16]; };     // rows

static Job job;
static const EdgeAnimSkeleton *skeleton;
static uint32_t skeleton_size;
static const EdgeAnimAnimation *clips[MOTIONS][FORMS];
static uint32_t clip_size[MOTIONS][FORMS];
static uint8_t wave_weights[ROOM + 4];
static volatile bool leave;

static uint32_t address(const volatile void *p) { return uint32_t(uintptr_t(p)); }

static Quaternion operator*(Quaternion a, Quaternion b)
{
    return { a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
             a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z };
}
static Quaternion about_x(float a) { return { sinf(a / 2), 0, 0, cosf(a / 2) }; }
static Quaternion about_y(float a) { return { 0, sinf(a / 2), 0, cosf(a / 2) }; }
static Quaternion about_z(float a) { return { 0, 0, sinf(a / 2), cosf(a / 2) }; }

// ---- The figure -----------------------------------------------------------------

enum { HIPS, SPINE, CHEST, NECK, HEAD, ARM_L, FOREARM_L, HAND_L, ARM_R, FOREARM_R, HAND_R, THIGH_L, SHIN_L, FOOT_L, THIGH_R, SHIN_R, FOOT_R };

// Its left side is at x > 0, and it looks along z.
static const struct {
    const char *name;
    int parent;
    float offset[3];
    float from[3], to[3];           // a box
} figure[JOINTS] = {
    { "hips",      -1,        { 0, 1.0f, 0 },         { -0.16f, -0.08f, -0.09f }, { 0.16f, 0.10f, 0.09f } },
    { "spine",     HIPS,      { 0, 0.12f, 0 },        { -0.13f, 0, -0.08f },      { 0.13f, 0.18f, 0.08f } },
    { "chest",     SPINE,     { 0, 0.20f, 0 },        { -0.19f, 0, -0.10f },      { 0.19f, 0.27f, 0.10f } },
    { "neck",      CHEST,     { 0, 0.27f, 0 },        { -0.05f, 0.01f, -0.05f },  { 0.05f, 0.08f, 0.05f } },
    { "head",      NECK,      { 0, 0.09f, 0.01f },    { -0.10f, 0, -0.11f },      { 0.10f, 0.24f, 0.12f } },
    { "arm_l",     CHEST,     { 0.25f, 0.23f, 0 },    { -0.05f, -0.27f, -0.05f }, { 0.05f, 0.03f, 0.05f } },
    { "forearm_l", ARM_L,     { 0, -0.29f, 0 },       { -0.04f, -0.25f, -0.04f }, { 0.04f, 0.01f, 0.04f } },
    { "hand_l",    FOREARM_L, { 0, -0.27f, 0 },       { -0.02f, -0.15f, -0.05f }, { 0.02f, 0.01f, 0.05f } },
    { "arm_r",     CHEST,     { -0.25f, 0.23f, 0 },   { -0.05f, -0.27f, -0.05f }, { 0.05f, 0.03f, 0.05f } },
    { "forearm_r", ARM_R,     { 0, -0.29f, 0 },       { -0.04f, -0.25f, -0.04f }, { 0.04f, 0.01f, 0.04f } },
    { "hand_r",    FOREARM_R, { 0, -0.27f, 0 },       { -0.02f, -0.15f, -0.05f }, { 0.02f, 0.01f, 0.05f } },
    { "thigh_l",   HIPS,      { 0.09f, -0.08f, 0 },   { -0.07f, -0.42f, -0.07f }, { 0.07f, 0.02f, 0.07f } },
    { "shin_l",    THIGH_L,   { 0, -0.44f, 0 },       { -0.05f, -0.40f, -0.05f }, { 0.05f, 0.01f, 0.05f } },
    { "foot_l",    SHIN_L,    { 0, -0.42f, 0 },       { -0.05f, -0.05f, -0.07f }, { 0.05f, 0.03f, 0.17f } },
    { "thigh_r",   HIPS,      { -0.09f, -0.08f, 0 },  { -0.07f, -0.42f, -0.07f }, { 0.07f, 0.02f, 0.07f } },
    { "shin_r",    THIGH_R,   { 0, -0.44f, 0 },       { -0.05f, -0.40f, -0.05f }, { 0.05f, 0.01f, 0.05f } },
    { "foot_r",    SHIN_R,    { 0, -0.42f, 0 },       { -0.05f, -0.05f, -0.07f }, { 0.05f, 0.03f, 0.17f } },
};

struct Pose {
    float joint[JOINTS][12];        // rotation, translation and 1, scale and 1
    float channel[CHANNELS];
};

static Pose base_pose()
{
    Pose p = {};
    for (int j = 0; j < JOINTS; ++j) {
        const float *const o = figure[j].offset;
        const float v[12] = { 0, 0, 0, 1, o[0], o[1], o[2], 1, 1, 1, 1, 1 };
        memcpy(p.joint[j], v, sizeof v);
    }
    return p;
}

// What the animations are made of.  AT: 0 to 1 is one turn.
static Pose source(Motion motion, float at)
{
    Pose p = base_pose();
    const float turn = 2 * float(M_PI) * at, size = motion == RUN ? 1.0f : 0.55f;
    const auto set = [&](int joint, Quaternion q) { memcpy(p.joint[joint], &q, sizeof q); };
    if (motion == WAVE) {           // what it adds: weights leave only one arm
        const float v[12] = { 0, 0, 0, 1, 0, 0, 0, 1, 1, 1, 1, 1 };
        for (auto &j : p.joint) memcpy(j, v, sizeof v);
        set(ARM_R, about_z(-2.2f));
        set(FOREARM_R, about_z(-0.4f + 0.5f * sinf(2 * turn)));
        p.channel[0] = 0.5f + 0.5f * sinf(turn);
        return p;
    }
    for (int side = 0; side < 2; ++side) {
        const float a = turn + (side ? float(M_PI) : 0);
        const int leg = side ? THIGH_R : THIGH_L, arm = side ? ARM_R : ARM_L;
        const float lift = fmaxf(0, cosf(a));
        set(leg, about_x(-0.9f * size * sinf(a) - 0.15f * size));
        set(leg + 1, about_x((1.4f * lift + 0.2f) * size));
        set(leg + 2, about_x(-0.4f * size * sinf(a + 0.5f)));
        set(arm, about_x(0.9f * size * sinf(a)) * about_z(side ? -0.08f : 0.08f));
        set(arm + 1, about_x(motion == RUN ? -1.6f : -0.3f - 0.2f * sinf(a)));
    }
    set(HIPS, about_y(0.15f * size * sinf(turn)));
    set(SPINE, about_x(motion == RUN ? 0.2f : 0.04f));
    set(CHEST, about_y(-0.3f * size * sinf(turn)));
    set(HEAD, about_x(0.06f * sinf(2 * turn)));
    p.joint[HIPS][5] += 0.05f * size * cosf(2 * turn);
    for (int i = 8; i < 11; ++i) p.joint[HEAD][i] = motion == RUN ? 1.1f : 1.0f + 0.05f * sinf(turn);
    p.channel[0] = 0.5f - 0.5f * cosf(turn);
    p.channel[1] = motion == RUN ? 6.0f : 1.5f;     // metres per second
    return p;
}

static const void *aligned_copy(const std::vector<uint8_t> &data)
{
    void *const p = memalign(128, (data.size() + 127) & ~size_t(127));
    memcpy(p, data.data(), data.size());
    return p;
}

static void make_files()
{
    const Pose base = base_pose();
    std::vector<anim_file::Joint> joints;
    for (int j = 0; j < JOINTS; ++j) {
        anim_file::Joint joint = { figure[j].name, figure[j].parent, {} };
        memcpy(joint.base, base.joint[j], sizeof joint.base);
        joints.push_back(joint);
    }
    const auto file = anim_file::skeleton(joints, { EDGE_ANIM_USER_CHANNEL_FLAG_CLAMP01, 0 });
    skeleton = static_cast<const EdgeAnimSkeleton *>(aligned_copy(file));
    skeleton_size = uint32_t(file.size());
    wave_weights[ARM_R] = wave_weights[FOREARM_R] = wave_weights[ROOM] = 255;

    for (int m = 0; m < MOTIONS; ++m) {
        anim_file::Clip clip = { JOINTS, CHANNELS, LAST + 1, RATE, 12 };
        std::vector<Pose> pose;
        for (int f = 0; f <= LAST; ++f) pose.push_back(source(Motion(m), float(f) / LAST));
        for (int track = 0; track < 3 * JOINTS + CHANNELS; ++track) {
            const int joint = track / 3;
            const anim_file::Kind kind = joint == JOINTS ? anim_file::USER : anim_file::Kind(track % 3);
            const int width = anim_file::width(kind);
            anim_file::Track t = { kind, uint16_t(kind == anim_file::USER ? track - 3 * JOINTS : joint), {}, {} };
            const auto values = [&](const Pose &p) { return kind == anim_file::USER ? &p.channel[t.index] : &p.joint[joint][4 * kind]; };
            bool moves = false;
            for (const Pose &p : pose) {
                t.values.insert(t.values.end(), values(p), values(p) + width);
                moves = moves || memcmp(values(p), values(pose[0]), sizeof(float) * width) != 0;
            }
            if (!moves) {
                // The base pose of the skeleton needs no track.
                if (memcmp(values(pose[0]), values(base), sizeof(float) * width) == 0) continue;
                t.values.resize(width);
            } else {
                anim_file::drop_frames(t, clip.set_frames, 0.0005f);
            }
            clip.tracks.push_back(t);
        }
        if (m == WAVE) clip.weights.assign(wave_weights, wave_weights + sizeof wave_weights);
        for (int form = 0; form < FORMS; ++form) {
            clip.flags = form == RAW ? EDGE_ANIM_FLAG_RAW_R : 0;
            if (form == PACKED) anim_file::pack(clip, 15, 0.0003f);
            const auto data = anim_file::animation(clip);
            clips[m][form] = static_cast<const EdgeAnimAnimation *>(aligned_copy(data));
            clip_size[m][form] = uint32_t(data.size());
        }
    }
}

// ---- The SPU --------------------------------------------------------------------

static sys_spu_image_t image;
static sys_spu_thread_group_t group;

static int make_group()
{
    int rc = sys_spu_initialize(6, 0);
    if (rc != CELL_OK && rc != int(EBUSY))
        return rc;
    rc = sys_spu_image_import(&image, spu_anim_bin, SYS_SPU_IMAGE_PROTECT);
    if (rc != CELL_OK)
        return rc;
    sys_spu_thread_t thread;
    sys_spu_thread_group_attribute_t ga = {};
    ga.nsize = 5;
    ga.name = "anim";
    sys_spu_thread_attribute_t ta = { .name = "anim", .nsize = 5, .option = SPU_THREAD_ATTR_NONE };
    sys_spu_thread_argument_t arg = { uint64_t(uintptr_t(&job)), 0, 0, 0 };
    rc = sys_spu_thread_group_create(&group, 1, 100, &ga);
    return rc == CELL_OK ? sys_spu_thread_initialize(&thread, group, 0, &image, &ta, &arg) : rc;
}

static void make_job()
{
    static uint8_t poses[16 * 1024] __attribute__((aligned(128)));
    edgeAnimPpuInitialize(&job.context, 1, 1, sizeof poses, poses);
    job.skeleton = address(skeleton);
    job.skeleton_size = skeleton_size;
    job.poses = 6;
    // All joints of the figure have the axes of the world in the base pose, so
    // each turns in the same way.
    int n = 0;
    for (int j = 0; j < JOINTS; ++j) {
        const bool left = strstr(figure[j].name, "_l") != nullptr, right = strstr(figure[j].name, "_r") != nullptr;
        if (!right) job.mirror[n++] = { uint16_t(j), uint16_t(left ? j + 3 : j), EDGE_ANIM_MIRROR_SPEC_NON_PAIRED };
    }
    job.mirror_pairs = n;
}

static EdgeAnimBlendLeaf leaf(Motion motion, Form form, float seconds, uint16_t flags = 0)
{
    const EdgeAnimAnimation *const a = clips[motion][form];
    return { const_cast<EdgeAnimAnimation *>(a), a->sizeHeader, seconds, flags };
}
static int16_t at_leaf(int i) { return int16_t(EDGE_ANIM_BLEND_TREE_INDEX_LEAF | i); }
static int16_t at_branch(int i) { return int16_t(EDGE_ANIM_BLEND_TREE_INDEX_BRANCH | i); }

static bool run()
{
    job.failed = 1;
    __asm__ volatile("sync");
    int cause, status, rc = sys_spu_thread_group_start(group);
    if (rc == CELL_OK)
        rc = sys_spu_thread_group_join(group, &cause, &status);
    if (rc != CELL_OK || job.failed)
        printf("  SPU: %#x, failed %u\n", rc, unsigned(job.failed));
    return rc == CELL_OK && !job.failed;
}

// ---- The test -------------------------------------------------------------------

static Pose evaluate(Motion motion, Form form, float seconds)
{
    Pose p;
    for (int j = 0; j < JOINTS; ++j) {
        EdgeAnimJointTransform t;
        edgeAnimEvaluateJoint(&t, clips[motion][form], skeleton, j, seconds);
        memcpy(p.joint[j], static_cast<const void *>(&t), sizeof t);
    }
    for (int c = 0; c < CHANNELS; ++c) p.channel[c] = edgeAnimEvaluateUserChannel(clips[motion][form], skeleton, c, seconds);
    return p;
}

static Quaternion slerp(const float *a, const float *b, float f)
{
    const float side = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3] < 0 ? -1 : 1;
    float chord = 0, wa = 1 - f, wb = f;
    for (int i = 0; i < 4; ++i) chord += (a[i] - side * b[i]) * (a[i] - side * b[i]);
    if (chord > 1e-7f) {
        const float angle = 2 * asinf(sqrtf(chord) / 2);
        wa = sinf(wa * angle) / sinf(angle);
        wb = sinf(wb * angle) / sinf(angle);
    }
    wb *= side;
    return { a[0] * wa + b[0] * wb, a[1] * wa + b[1] * wb, a[2] * wa + b[2] * wb, a[3] * wa + b[3] * wb };
}

static Pose blend(const Pose &a, const Pose &b, float f)
{
    Pose p = a;
    for (int j = 0; j < JOINTS; ++j) {
        const Quaternion q = slerp(a.joint[j], b.joint[j], f);
        memcpy(p.joint[j], &q, sizeof q);
        for (int i = 4; i < 12; ++i) p.joint[j][i] = a.joint[j][i] + (b.joint[j][i] - a.joint[j][i]) * f;
    }
    for (int c = 0; c < CHANNELS; ++c) p.channel[c] = a.channel[c] + (b.channel[c] - a.channel[c]) * f;
    return p;
}

// The wave on top: rotations multiplied, translations added, scales multiplied.
static Pose add(const Pose &a, const Pose &b, float f)
{
    Pose all = a;
    for (int j = 0; j < JOINTS; ++j) {
        if (!wave_weights[j]) continue;
        Quaternion x, y;
        memcpy(&x, a.joint[j], sizeof x);
        memcpy(&y, b.joint[j], sizeof y);
        const Quaternion q = x * y;
        memcpy(all.joint[j], &q, sizeof q);
        for (int i = 4; i < 7; ++i) all.joint[j][i] += b.joint[j][i];
        for (int i = 8; i < 11; ++i) all.joint[j][i] *= b.joint[j][i];
    }
    all.channel[0] += b.channel[0];
    Pose p = blend(a, all, f);
    p.channel[0] = fminf(1, fmaxf(0, p.channel[0]));
    return p;
}

static Pose mirrored(const Pose &a)
{
    Pose p = a;
    for (int j = 0; j < JOINTS; ++j) {
        const int from = strstr(figure[j].name, "_l") ? j + 3 : strstr(figure[j].name, "_r") ? j - 3 : j;
        const float *const v = a.joint[from];
        const float w[12] = { v[0], -v[1], -v[2], v[3], -v[4], v[5], v[6], 1, v[8], v[9], v[10], 1 };
        memcpy(p.joint[j], w, sizeof w);
    }
    return p;
}

// The largest difference; rotations Q and -Q are the same.
static float difference(const Pose &a, const Pose &b)
{
    float worst = 0;
    for (int j = 0; j < JOINTS; ++j) {
        const float *const x = a.joint[j], *const y = b.joint[j];
        const float side = x[0] * y[0] + x[1] * y[1] + x[2] * y[2] + x[3] * y[3] < 0 ? -1 : 1;
        for (int i = 0; i < 12; ++i) worst = fmaxf(worst, fabsf(x[i] - (i < 4 ? side : 1) * y[i]));
    }
    for (int c = 0; c < CHANNELS; ++c) worst = fmaxf(worst, fabsf(a.channel[c] - b.channel[c]));
    return worst;
}

static Pose answer()
{
    Pose p;
    memcpy(p.joint, static_cast<const void *>(job.joints), sizeof p.joint);
    memcpy(p.channel, job.channels, sizeof p.channel);
    return p;
}

static bool full_weights()
{
    for (int j = 0; j < JOINTS; ++j)
        if (job.weights[j] != 255) return false;
    return job.channel_weights[0] == 255 && job.channel_weights[1] == 255;
}

// World matrices of P, joint after joint.
static float world_difference(const Pose &p)
{
    float world[JOINTS][12], worst = 0;
    float place[12];
    memcpy(place, static_cast<const void *>(&job.place), sizeof place);
    const auto matrix = [](const float *j, float *m) {
        const float x = j[0], y = j[1], z = j[2], w = j[3];
        const float r[9] = { 1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w),
                             2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w),
                             2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y) };
        for (int i = 0; i < 12; ++i) m[i] = i % 4 == 3 ? j[4 + i / 4] : r[i / 4 * 3 + i % 4] * j[8 + i % 4];
    };
    float top[12];
    matrix(place, top);
    for (int j = 0; j < JOINTS; ++j) {
        float own[12];
        const float *const above = figure[j].parent < 0 ? top : world[figure[j].parent];
        matrix(p.joint[j], own);
        for (int i = 0; i < 12; ++i) {
            const float *const row = above + i / 4 * 4;
            world[j][i] = row[0] * own[i % 4] + row[1] * own[4 + i % 4] + row[2] * own[8 + i % 4] + (i % 4 == 3 ? row[3] : 0);
            worst = fmaxf(worst, fabsf(world[j][i] - job.world[j][i]));
        }
    }
    return worst;
}

static void set_place(float x, float angle)
{
    const Quaternion q = about_y(angle);
    const float v[12] = { q.x, q.y, q.z, q.w, x, 0, 0, 1, 1, 1, 1, 1 };
    memcpy(static_cast<void *>(&job.place), v, sizeof v);
}

static bool test()
{
    bool ok = edgeAnimSkeletonGetJointIndexByName(skeleton, "hand_r") == HAND_R && edgeAnimSkeletonGetJointParent(skeleton, HAND_R) == FOREARM_R &&
              edgeAnimSkeletonGetJointParent(skeleton, HIPS) == -1 && edgeAnimSkeletonGetJointIndexByName(skeleton, "tail") == -1;
    const double cycles = 3.2e9 / double(sys_time_get_timebase_frequency());
    set_place(0.5f, 0.8f);

    // Each animation in each form.
    for (int form = 0; form < FORMS; ++form) {
        float apart = 0, from_source = 0;
        uint32_t ticks = 0, runs = 0, size = 0;
        for (int m = 0; m < MOTIONS; ++m) {
            size += clip_size[m][form];
            for (int i = 0; i <= 2 * LAST + 2 && ok; ++i, ++runs) {
                const float seconds = float(i) / (2 * RATE);      // the last ones are behind the end
                job.leaves[0] = leaf(Motion(m), Form(form), seconds);
                job.root = uint16_t(at_leaf(0));
                ok = run();
                apart = fmaxf(apart, difference(answer(), evaluate(Motion(m), Form(form), seconds)));
                if (!(i & 1) && i <= 2 * LAST) from_source = fmaxf(from_source, difference(answer(), source(Motion(m), float(i / 2) / LAST)));
                ok = ok && (m == WAVE ? memcmp(job.weights, wave_weights, JOINTS) == 0 : full_weights());
                ticks += job.ticks;
            }
        }
        printf("  %s: %u bytes; SPU and PPU differ by %.1e, from the source %.1e; %.0f SPU cycles for a joint\n", form_name[form],
               unsigned(size), double(apart), double(from_source), ticks * cycles / runs / JOINTS);
        // Packed, the three parts of the head's scale have 10 bits each.
        ok = ok && apart < 5e-6f && from_source < (form == PACKED ? 0.0025f : 0.001f);
    }

    // Walk and run, the wave on top, and the whole mirrored.
    float tree = 0, world = 0;
    uint32_t ticks = 0, ticks_world = 0, runs = 0;
    for (int i = 0; i < 40 && ok; ++i, ++runs) {
        const float seconds = float(i) * 0.0243f, share = float(i) / 39, wave = float(i % 5) / 4;
        job.leaves[0] = leaf(WALK, PACKED, seconds);
        job.leaves[1] = leaf(RUN, SMALL, seconds);
        job.leaves[2] = leaf(WAVE, RAW, 1 - seconds);
        job.branches[0] = { EDGE_ANIM_BLENDOP_BLEND_LINEAR, at_leaf(0), at_leaf(1), share };
        job.branches[1] = { EDGE_ANIM_BLENDOP_BLEND_ADD_DELTA_RIGHT, at_branch(0), at_leaf(2), wave, uint16_t(i & 1 ? EDGE_ANIM_FLAG_MIRROR : 0) };
        job.root = uint16_t(at_branch(1));
        ok = run() && full_weights();
        Pose p = add(blend(evaluate(WALK, PACKED, seconds), evaluate(RUN, SMALL, seconds), share), evaluate(WAVE, RAW, 1 - seconds), wave);
        if (i & 1) p = mirrored(p);
        tree = fmaxf(tree, difference(answer(), p));
        world = fmaxf(world, world_difference(p));
        ticks += job.ticks;
        ticks_world += job.ticks_world;
    }
    printf("  tree of 3 animations: differs by %.1e, world matrices by %.1e; %.0f and %.0f SPU cycles for a joint\n", double(tree), double(world),
           ticks * cycles / runs / JOINTS, ticks_world * cycles / runs / JOINTS);
    ok = ok && tree < 5e-6f && world < 2e-5f;

    // Nine poses on the stack: three in the local store, then all.
    Pose p = evaluate(RUN, SMALL, 0.9f);
    for (int i = 7; i >= 0; --i) {
        const float share = 0.2f + 0.08f * float(i), seconds = 0.1f * float(i);
        p = blend(evaluate(i & 1 ? RUN : WALK, Form(i % 3), seconds), p, share);
        job.leaves[i] = leaf(i & 1 ? RUN : WALK, Form(i % 3), seconds);
        job.branches[i] = { EDGE_ANIM_BLENDOP_BLEND_LINEAR, at_leaf(i), i == 7 ? at_leaf(8) : at_branch(i + 1), share };
    }
    job.leaves[8] = leaf(RUN, SMALL, 0.9f);
    job.root = uint16_t(at_branch(0));
    Pose got[2];
    for (int i = 0; i < 2 && ok; ++i) {
        job.poses = i ? 10 : 3;
        ok = run() && full_weights();
        got[i] = answer();
    }
    job.poses = 6;
    const float deep = difference(got[0], p);
    const bool same = memcmp(&got[0], &got[1], sizeof got[0]) == 0;
    printf("  9 poses on the stack: differs by %.1e; 3 and 10 poses in the local store: %s\n", double(deep), same ? "equal" : "NOT equal");
    return ok && deep < 5e-6f && same;
}

// ---- The screen -----------------------------------------------------------------

struct Vertex { float position[3], normal[3]; };
enum { BOX = 36, FIGURES = 2 };

static void draw_boxes(Vertex *v)
{
    for (int j = 0; j < JOINTS; ++j) {
        const float *const m = job.world[j];
        for (int face = 0; face < 6; ++face) {
            // Two triangles, counter-clockwise from outside.
            const int axis = face / 2, u = (axis + 1) % 3, w = (axis + 2) % 3;
            const bool far = face & 1;
            static const uint8_t corner[6] = { 0, 1, 2, 2, 1, 3 };
            for (int k = 0; k < 6; ++k, ++v) {
                const int c = corner[far ? k : 5 - k];
                float p[3];
                p[axis] = (far ? figure[j].to : figure[j].from)[axis];
                p[u] = (c & 1 ? figure[j].to : figure[j].from)[u];
                p[w] = (c & 2 ? figure[j].to : figure[j].from)[w];
                for (int r = 0; r < 3; ++r) {
                    const float *const row = m + 4 * r;
                    v->position[r] = row[0] * p[0] + row[1] * p[1] + row[2] * p[2] + row[3];
                    v->normal[r] = far ? row[axis] : -row[axis];
                }
            }
        }
    }
}

static void on_event(uint64_t status, uint64_t, void *)
{
    if (status == CELL_SYSUTIL_REQUEST_EXITGAME)
        leave = true;
}

static bool show(CellGcmContextData *ctx, uint8_t *memory)
{
    const CGprogram vertex_program = CGprogram(light_v_vpo), fragment_program = CGprogram(light_f_fpo);
    cellGcmCgInitProgram(vertex_program);
    cellGcmCgInitProgram(fragment_program);
    uint32_t size, fragment_offset, local;
    void *vertex_code, *code;
    cellGcmCgGetUCode(vertex_program, &vertex_code, &size);
    cellGcmCgGetUCode(fragment_program, &code, &size);
    CellGcmConfig config;
    cellGcmGetConfiguration(&config);
    memcpy(config.localAddress, code, size);
    cellGcmAddressToOffset(config.localAddress, &fragment_offset);
    cellGcmAddressToOffset(static_cast<uint8_t *>(config.localAddress) + 0x100000, &local);
    const CGparameter view_projection = cellGcmCgGetNamedParameter(vertex_program, "view_projection");

    videoState state;
    videoResolution screen;
    videoConfiguration video = {};
    if (videoGetState(0, 0, &state) != 0 || videoGetResolution(state.displayMode.resolution, &screen) != 0)
        return false;
    const uint32_t pitch = cellGcmGetTiledPitchSize(screen.width * 4), bytes = (pitch * screen.height + 0xffff) & ~0xffffu;
    video.resolution = state.displayMode.resolution;
    video.format = VIDEO_BUFFER_FORMAT_XRGB;
    video.pitch = pitch;
    if (videoConfigure(0, &video, nullptr, 0) != 0)
        return false;
    cellGcmSetFlipMode(CELL_GCM_DISPLAY_VSYNC);
    for (uint8_t i = 0; i < 2; ++i)
        cellGcmSetDisplayBuffer(i, local + i * bytes, pitch, screen.width, screen.height);

    // x to the right, 1.8 m above the floor in the middle of the picture.
    const float f = 2.2f, n = 0.5f, e = 50, aspect = float(screen.width) / float(screen.height), back = 5;
    const Matrix camera = { { f / aspect, 0, 0, 0,  0, f, 0, -0.95f * f,
                              0, 0, (e + n) / (n - e), 2 * e * n / (n - e) - back * (e + n) / (n - e),  0, 0, -1, back } };
    cellGcmResetFlipStatus();
    cellGcmSetFlip(ctx, 1);
    cellGcmFlush(ctx);
    bool ok = true;
    for (int frame = 0; frame < FRAMES && ok && !leave; ++frame) {
        cellSysutilCheckCallback();
        // Two figures: 5 s from a walk to a run and back, and a wave in between.
        const float time = float(frame) / 60, share = 0.5f - 0.5f * cosf(2 * float(M_PI) * time / 5);
        const float wave = fmaxf(0, fminf(1, 3 * sinf(2 * float(M_PI) * time / 5)));
        const uint8_t buffer = frame & 1;
        Vertex *const vertexes = reinterpret_cast<Vertex *>(memory) + buffer * FIGURES * JOINTS * BOX;
        for (int i = 0; i < FIGURES && ok; ++i) {
            const float at = fmodf(time * 1.1f, 1);
            job.leaves[0] = leaf(WALK, PACKED, at);
            job.leaves[1] = leaf(RUN, PACKED, at);
            job.leaves[2] = leaf(WAVE, PACKED, at);
            job.branches[0] = { EDGE_ANIM_BLENDOP_BLEND_LINEAR, at_leaf(0), at_leaf(1), share };
            job.branches[1] = { EDGE_ANIM_BLENDOP_BLEND_ADD_DELTA_RIGHT, at_branch(0), at_leaf(2), wave, uint16_t(i ? EDGE_ANIM_FLAG_MIRROR : 0) };
            job.root = uint16_t(at_branch(1));
            set_place(i ? 0.75f : -0.75f, 0.6f * sinf(time));
            ok = run();
            draw_boxes(vertexes + i * JOINTS * BOX);
        }
        if (!ok) break;

        cellGcmSetWaitFlip(ctx);
        CellGcmSurface s = {};
        s.type = CELL_GCM_SURFACE_PITCH;
        s.antialias = CELL_GCM_SURFACE_CENTER_1;
        s.colorFormat = CELL_GCM_SURFACE_X8R8G8B8_O8R8G8B8;
        s.colorTarget = CELL_GCM_SURFACE_TARGET_0;
        s.colorLocation[0] = CELL_GCM_LOCATION_LOCAL;
        s.colorOffset[0] = local + buffer * bytes;
        s.colorPitch[0] = pitch;
        s.colorPitch[1] = s.colorPitch[2] = s.colorPitch[3] = 64;
        s.depthFormat = CELL_GCM_SURFACE_Z24S8;
        s.depthLocation = CELL_GCM_LOCATION_LOCAL;
        s.depthOffset = local + 2 * bytes;
        s.depthPitch = pitch;
        s.width = screen.width;
        s.height = screen.height;
        cellGcmSetSurface(ctx, &s);
        const float w = screen.width * 0.5f, h = screen.height * 0.5f;
        const float scale[4] = { w, -h, 0.5f, 0 }, offset[4] = { w, h, 0.5f, 0 };
        cellGcmSetViewport(ctx, 0, 0, screen.width, screen.height, 0.0f, 1.0f, scale, offset);
        cellGcmSetScissor(ctx, 0, 0, screen.width, screen.height);
        cellGcmSetColorMask(ctx, CELL_GCM_COLOR_MASK_R | CELL_GCM_COLOR_MASK_G | CELL_GCM_COLOR_MASK_B | CELL_GCM_COLOR_MASK_A);
        cellGcmSetDepthTestEnable(ctx, CELL_GCM_TRUE);
        cellGcmSetDepthMask(ctx, CELL_GCM_TRUE);
        cellGcmSetDepthFunc(ctx, CELL_GCM_LESS);
        cellGcmSetClearColor(ctx, 0xff181820);
        cellGcmSetClearDepthStencil(ctx, 0xffffff00);
        cellGcmSetClearSurface(ctx, CELL_GCM_CLEAR_Z | CELL_GCM_CLEAR_S | CELL_GCM_CLEAR_R | CELL_GCM_CLEAR_G | CELL_GCM_CLEAR_B | CELL_GCM_CLEAR_A);
        cellGcmSetVertexProgram(ctx, vertex_program, vertex_code);
        cellGcmSetVertexProgramParameter(ctx, view_projection, camera.m);
        cellGcmSetFragmentProgram(ctx, fragment_program, fragment_offset);
        cellGcmSetFrontFace(ctx, CELL_GCM_CCW);
        cellGcmSetCullFace(ctx, CELL_GCM_BACK);
        cellGcmSetCullFaceEnable(ctx, CELL_GCM_TRUE);
        uint32_t place;
        cellGcmAddressToOffset(vertexes, &place);
        cellGcmSetVertexDataArray(ctx, 0, 0, sizeof(Vertex), 3, CELL_GCM_VERTEX_F, CELL_GCM_LOCATION_MAIN, place);
        cellGcmSetVertexDataArray(ctx, 2, 0, sizeof(Vertex), 3, CELL_GCM_VERTEX_F, CELL_GCM_LOCATION_MAIN, place + 12);
        cellGcmSetInvalidateVertexCache(ctx);
        cellGcmSetDrawArrays(ctx, CELL_GCM_PRIMITIVE_TRIANGLES, 0, FIGURES * JOINTS * BOX);
        cellGcmFlush(ctx);
        while (cellGcmGetFlipStatus() != 0)
            sys_timer_usleep(200);
        cellGcmResetFlipStatus();
        cellGcmSetFlip(ctx, buffer);
        cellGcmFlush(ctx);
    }
    cellGcmFinish(ctx, 1000);
    return ok;
}

int main()
{
    printf("hello-edge-anim: blended animations on an SPU\n");
    make_files();
    make_job();
    const int rc = make_group();
    if (rc != CELL_OK) {
        printf("  SPU thread group: %#x\nhello-edge-anim: FAIL\n", rc);
        return 1;
    }
    const bool ok = test();
    printf("hello-edge-anim: %s\n", ok ? "PASS" : "FAIL");

    bool shown = false;
    sys_addr_t host;
    if (ok && gcm_host_buffer_alloc(HOST, &host) == CELL_OK && cellGcmInit(COMMANDS, HOST, reinterpret_cast<void *>(uintptr_t(host))) == 0) {
        cellSysutilRegisterCallback(0, on_event, nullptr);
        shown = show(gCellGcmCurrentContext, reinterpret_cast<uint8_t *>(uintptr_t(host)) + 2 * COMMANDS);
    }
    sys_spu_thread_group_destroy(group);
    sys_spu_image_close(&image);
    printf("hello-edge-anim: %s\n", shown ? "done" : "the picture was not shown");
    return shown ? 0 : 1;
}
