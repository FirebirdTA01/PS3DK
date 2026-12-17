/* hello-edge-animtool - make animation files with libedgeanimtool, play them on an SPU.
 *
 * An eel of 22 joints swims for ten seconds.  The PPU describes it with keys, as a tool
 * gets them from a modelling program, and lets the library write it as files in memory:
 * with floats, with 48 bit rotations and bit-packed.  An SPU plays each file with
 * libedgeanim at 32 times, and the PPU compares the poses with the formulas that the
 * keys came from.
 *
 * A second animation swims and looks around.  Only the difference to the first one is
 * stored; the SPU adds the two.
 *
 * Usually a tool on your computer makes such files ($PS3DK/share/edgeanimtool has the
 * same library for it); a program that makes animations while it runs can do it like
 * this one.
 *
 * Expected: one line for each file and "hello-edge-animtool: PASS". */
#include <errno.h>
#include <malloc.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <sstream>
#include <stdexcept>
#include <string>

#include <sys/process.h>
#include <sys/spu_image.h>
#include <sys/spu_initialize.h>
#include <sys/spu_thread.h>
#include <sys/spu_thread_group.h>
#include <sys/sys_time.h>

#include <edge/libedgeanimtool/libedgeanimtool_animation.h>
#include <edge/libedgeanimtool/libedgeanimtool_hashlist.h>

#include "job.h"
#include "spu_play_bin.h"

SYS_PROCESS_PARAM(1001, 0x10000);

using namespace Edge::Tools;

static constexpr unsigned FRAMES = 301;
static constexpr float PERIOD = 1 / 30.0f, TOLERANCE = 0.001f;

static Job job;
static Pose poses[TIMES];

/* ---- The eel -------------------------------------------------------------------- */

/* Joint 0 is the head and moves all others; LOOK: it also looks around. */
static Float4 rotation(unsigned joint, float t, bool look)
{
    const float side = 0.5f * (0.16f * sinf(2.5f * t - 0.35f * float(joint)) + (look && joint < 4 ? 0.2f * sinf(0.9f * t) : 0));
    const float roll = 0.5f * 0.1f * sinf(1.3f * t);
    /* Around y, then around x. */
    return { { { cosf(side) * sinf(roll), sinf(side) * cosf(roll), -sinf(side) * sinf(roll), cosf(side) * cosf(roll) } } };
}
static Float4 position(unsigned joint, float t)
{
    if (joint) return { { { 0, 0, -0.4f, 0 } } };
    return { { { 0.5f * sinf(0.6f * t), 0.2f * sinf(1.1f * t), 1.5f * t, 0 } } };
}
static float light(float t) { return 0.5f + 0.5f * sinf(3.0f * t); }

static Skeleton skeleton()
{
    Skeleton s;
    s.m_numJoints = JOINTS;
    s.m_numUserChannels = CHANNELS;
    for (unsigned i = 0; i < JOINTS; ++i) {
        s.m_basePose.push_back({ { { { 0, 0, 0, 1 } } }, position(i, 0), { { { 1, 1, 1, 0 } } } });
        s.m_parentIndices.push_back(int(i) - 1);
        s.m_scaleCompensateFlags.push_back(false);
        s.m_jointNameHashes.push_back(GenerateNameHash("eel" + std::to_string(i)));
    }
    s.m_userChannelInfoArray.push_back({ GenerateNameHash("skin"), GenerateNameHash("light"), 0, EDGE_ANIM_USER_CHANNEL_FLAG_CLAMP01 });
    return s;
}

static Animation animation(const Skeleton &s, bool look)
{
    Animation a;
    a.m_period = PERIOD;
    a.m_endTime = float(FRAMES - 1) * PERIOD;
    a.m_jointAnimations.resize(JOINTS);
    a.m_userChannelAnimations.resize(CHANNELS);
    for (unsigned f = 0; f < FRAMES; ++f) {
        const float t = float(f) * PERIOD;
        for (unsigned i = 0; i < JOINTS; ++i) {
            JointAnimation &j = a.m_jointAnimations[i];
            j.m_jointName = s.m_jointNameHashes[i];
            j.m_rotationAnimation.push_back({ t, rotation(i, t, look) });
            j.m_translationAnimation.push_back({ t, position(i, t) });
        }
        a.m_userChannelAnimations[0].m_animation.push_back({ t, { { { light(t), 0, 0, 0 } } } });
    }
    return a;
}

/* ---- Files in memory ------------------------------------------------------------ */

static void *aligned_copy(const std::string &data)
{
    void *const p = memalign(128, (data.size() + 127) & ~size_t(127));
    if (p) memcpy(p, data.data(), data.size());
    return p;
}

static EdgeAnimAnimation *file_of(const Animation &a, const Skeleton &s, const CompressionInfo &info, size_t &size, uint64_t &time)
{
    const uint64_t start = sys_time_get_system_time();
    std::stringstream stream(std::ios::in | std::ios::out | std::ios::binary);
    ExportAnimation("eel", &stream, a, s, true, false, info, true, TOLERANCE);
    time = sys_time_get_system_time() - start;
    const std::string data = stream.str();
    size = data.size();
    return static_cast<EdgeAnimAnimation *>(aligned_copy(data));
}

/* ---- The SPU -------------------------------------------------------------------- */

static int play()
{
    sys_spu_image_t image;
    sys_spu_thread_group_t group;
    sys_spu_thread_t thread;
    int cause, status = -1;
    int rc = sys_spu_image_import(&image, spu_play_bin, SYS_SPU_IMAGE_PROTECT);
    if (rc != CELL_OK) return rc;
    sys_spu_thread_group_attribute_t ga = {};
    ga.nsize = 5, ga.name = "play";
    sys_spu_thread_attribute_t ta = { .name = "play", .nsize = 5, .option = SPU_THREAD_ATTR_NONE };
    sys_spu_thread_argument_t arg = { uint64_t(uintptr_t(&job)), 0, 0, 0 };
    rc = sys_spu_thread_group_create(&group, 1, 100, &ga);
    if (rc == CELL_OK) {
        rc = sys_spu_thread_initialize(&thread, group, 0, &image, &ta, &arg);
        if (rc == CELL_OK) rc = sys_spu_thread_group_start(group);
        if (rc == CELL_OK) rc = sys_spu_thread_group_join(group, &cause, &status);
        sys_spu_thread_group_destroy(group);
    }
    sys_spu_image_close(&image);
    return rc;
}

/* Plays a file, with DELTA on top, and compares. */
static bool check(const char *name, EdgeAnimAnimation *file, EdgeAnimAnimation *delta, size_t size, uint64_t time)
{
    if (!file) {
        printf("  %s: no memory\n", name);
        return false;
    }
    job.animation = uint32_t(uintptr_t(file)), job.header_size = file->sizeHeader;
    job.delta = uint32_t(uintptr_t(delta)), job.delta_header_size = delta ? delta->sizeHeader : 0;
    job.failed = 1;
    /* At frames: between them the formulas are a little away from the keys. */
    unsigned frames[TIMES];
    for (unsigned i = 0; i < TIMES; ++i) {
        frames[i] = i * (FRAMES - 1) / (TIMES - 1);
        job.times[i] = float(frames[i]) * PERIOD;
    }
    memset(poses, 0xff, sizeof poses);
    const int rc = play();
    if (rc != CELL_OK || job.failed) {
        printf("  %s: the SPU failed, 0x%08x\n", name, unsigned(rc));
        return false;
    }
    float turn = 0, move = 0, channel = 0;
    const auto more = [](float &to, float x) { to = x >= 0 ? std::max(to, x) : INFINITY; };       /* also if not a number */
    for (unsigned i = 0; i < TIMES; ++i) {
        const float t = float(frames[i]) * PERIOD;
        for (unsigned k = 0; k < JOINTS; ++k) {
            float at[12];
            memcpy(at, &poses[i].joints[k], sizeof at);
            more(turn, QuatAbsError(at, rotation(k, t, delta != 0).m_data));
            const Float4 p = position(k, t);
            for (unsigned c = 0; c < 3; ++c) more(move, fabsf(at[4 + c] - p[c]));
        }
        more(channel, fabsf(poses[i].channels[0] - light(t)));
    }
    /* Two tolerances: of the keys that were left out, and of the packed numbers.  The
       sum of two files has both twice. */
    const float allowed = (delta ? 4.5f : 2.1f) * TOLERANCE;
    const bool ok = turn <= allowed && move <= allowed && channel <= allowed;
    printf("  %-18s %6u bytes, made in %4u ms, %5.2f us for a pose, errors %.5f %.5f %.5f: %s\n", name, unsigned(size),
           unsigned(time / 1000), double(job.ticks) * 1e6 / double(sys_time_get_timebase_frequency()) / TIMES, turn, move, channel, ok ? "ok" : "WRONG");
    return ok;
}

static bool run()
{
    const Skeleton s = skeleton();
    std::stringstream stream(std::ios::in | std::ios::out | std::ios::binary);
    ExportSkeleton("eel", &stream, s);
    const std::string data = stream.str();
    job.skeleton = uint32_t(uintptr_t(aligned_copy(data)));
    job.skeleton_size = uint32_t((data.size() + 15) & ~size_t(15));
    job.poses = uint32_t(uintptr_t(poses));
    if (!job.skeleton) return false;

    const Animation swim = animation(s, false), look = animation(s, true);
    const size_t all = JOINTS * 2 * FRAMES * sizeof(Float4) + FRAMES * sizeof(float);
    printf("  %u joints, %u frames: %u bytes of keys\n", unsigned(JOINTS), FRAMES, unsigned(all));

    CompressionInfo info;
    info.m_maxEvalBufferSize = BUFFER;
    size_t size;
    uint64_t time;
    bool ok = true;
    info.m_compressionTypeRotation = COMPRESSION_TYPE_NONE;
    EdgeAnimAnimation *file = file_of(swim, s, info, size, time);
    ok &= check("floats", file, 0, size, time);
    free(file);

    info.m_compressionTypeRotation = COMPRESSION_TYPE_SMALLEST_3;
    file = file_of(swim, s, info, size, time);
    ok &= check("48 bit rotations", file, 0, size, time);
    free(file);

    info.m_compressionTypeRotation = info.m_compressionTypeTranslation = info.m_compressionTypeUser = COMPRESSION_TYPE_BITPACKED;
    info.m_defaultToleranceRotation = info.m_defaultToleranceTranslation = info.m_defaultToleranceUser = TOLERANCE;
    file = file_of(swim, s, info, size, time);
    ok &= check("bit-packed", file, 0, size, time);

    /* Only what "look" has more than "swim". */
    Animation delta;
    GenerateAdditiveAnimation(delta, swim, look, s, false);
    EdgeAnimAnimation *const more = file_of(delta, s, info, size, time);
    ok &= more && check("swim and look", file, more, size, time);
    free(file);
    free(more);
    free(reinterpret_cast<void *>(uintptr_t(job.skeleton)));

    /* The library stops with an exception and a message. */
    bool refused = false;
    try {
        info.m_maxEvalBufferSize = 256;
        file_of(swim, s, info, size, time);
    } catch (const std::runtime_error &e) {
        refused = strstr(e.what(), "evaluation buffer") != 0;
    }
    printf("  a buffer that is too small: %s\n", refused ? "refused" : "WRONG");
    return ok && refused;
}

int main()
{
    printf("hello-edge-animtool: start\n");
    const int rc = sys_spu_initialize(6, 0);
    bool ok = false;
    if (rc != CELL_OK && rc != int(EBUSY)) {
        printf("  sys_spu_initialize: 0x%08x\n", unsigned(rc));
    } else {
        try {
            ok = run();
        } catch (const std::exception &e) {
            printf("  %s\n", e.what());
        }
    }
    printf("hello-edge-animtool: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
