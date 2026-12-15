// hello-ppu-sail: boots a cellSail player, changes a parameter, makes a
// descriptor for a file and shuts everything down again.
//
// Player calls that take a userParam are asynchronous.  Their result arrives
// in the notification callback, which this sample turns into a wait.
#include <cstdint>
#include <cstdio>
#include <malloc.h>

#include <cell/error.h>
#include <cell/sail.h>
#include <cell/sysmodule.h>
#include <sys/process.h>
#include <sys/timer.h>

SYS_PROCESS_PARAM(1001, 0x10000);

namespace {

constexpr uint64_t kBootParam = 0x5341494c424f4f54ULL; // any value: it comes back with the result

struct Completion {
    volatile bool done;
    volatile uint64_t result;
    volatile uint64_t userParam;
};

int failures;

void check(const char *what, int rc, bool ok)
{
    std::printf("[sail] %-28s %08x %s\n", what, static_cast<unsigned>(rc), ok ? "ok" : "FAIL");
    if (!ok)
        ++failures;
}

void *allocate(void *, size_t boundary, size_t size) { return memalign(boundary, size); }
void release(void *, size_t, void *p) { free(p); }

void onEvent(void *arg, CellSailEvent event, uint64_t arg0, uint64_t arg1)
{
    std::printf("[sail] event %u.%u  %llx %llx\n", static_cast<unsigned>(event.u32x2.major),
                static_cast<unsigned>(event.u32x2.minor),
                static_cast<unsigned long long>(arg0), static_cast<unsigned long long>(arg1));
    if (event.u32x2.major == CELL_SAIL_EVENT_PLAYER_CALL_COMPLETED
        && event.u32x2.minor == CELL_SAIL_PLAYER_CALL_BOOT) {
        auto *completion = static_cast<Completion *>(arg);
        completion->result = arg0;
        completion->userParam = arg1;
        completion->done = true;
    }
}

// The adapters hand decoded sound and pictures to the program.
int adapterMakeup(void *) { return CELL_OK; }
int adapterCleanup(void *) { return CELL_OK; }
int soundFormatChanged(void *, CellSailAudioFormat *, uint32_t) { return CELL_OK; }
int graphicsFormatChanged(void *, CellSailVideoFormat *, uint32_t) { return CELL_OK; }

} // namespace

int main()
{
    int rc = cellSysmoduleLoadModule(CELL_SYSMODULE_SAIL);
    check("load module", rc, rc == CELL_OK);

    CellSailMemAllocatorFuncs allocatorFuncs = { allocate, release };
    static CellSailMemAllocator allocator;
    rc = cellSailMemAllocatorInitialize(&allocator, &allocatorFuncs, nullptr);
    check("allocator", rc, rc == CELL_OK);

    static Completion boot;
    static CellSailPlayer player;
    CellSailPlayerAttribute attribute = {};
    attribute.playerPreset = CELL_SAIL_PLAYER_PRESET_AV_SYNC_59_94HZ;
    attribute.maxAudioStreamNum = 1;
    attribute.maxVideoStreamNum = 1;
    CellSailPlayerResource resource = {}; // pSpurs may stay null
    rc = cellSailPlayerInitialize2(&player, &allocator, onEvent, &boot, &attribute, &resource);
    check("player initialize", rc, rc == CELL_OK);
    if (rc != CELL_OK)
        return 1;

    uint64_t value = 0, unused = 0;
    rc = cellSailPlayerSetParameter(&player, CELL_SAIL_PARAMETER_SPURS_NUM_OF_SPUS, 2, 0);
    check("set number of SPUs", rc, rc == CELL_OK);
    rc = cellSailPlayerGetParameter(&player, CELL_SAIL_PARAMETER_SPURS_NUM_OF_SPUS, &value, &unused);
    check("read it back", rc, rc == CELL_OK && value == 2);

    // Every stream the attribute allows needs an adapter (or a renderer) before boot.
    static CellSailSoundAdapter soundAdapter;
    CellSailSoundAdapterFuncs soundFuncs = {};
    soundFuncs.pMakeup = adapterMakeup;
    soundFuncs.pCleanup = adapterCleanup;
    soundFuncs.pFormatChanged = soundFormatChanged;
    rc = cellSailSoundAdapterInitialize(&soundAdapter, &soundFuncs, nullptr);
    check("sound adapter", rc, rc == CELL_OK);
    rc = cellSailPlayerSetSoundAdapter(&player, 0, &soundAdapter);
    check("set sound adapter", rc, rc == CELL_OK);

    static CellSailGraphicsAdapter graphicsAdapter;
    CellSailGraphicsAdapterFuncs graphicsFuncs = {};
    graphicsFuncs.pMakeup = adapterMakeup;
    graphicsFuncs.pCleanup = adapterCleanup;
    graphicsFuncs.pFormatChanged = graphicsFormatChanged;
    rc = cellSailGraphicsAdapterInitialize(&graphicsAdapter, &graphicsFuncs, nullptr);
    check("graphics adapter", rc, rc == CELL_OK);
    rc = cellSailPlayerSetGraphicsAdapter(&player, 0, &graphicsAdapter);
    check("set graphics adapter", rc, rc == CELL_OK);

    rc = cellSailPlayerBoot(&player, kBootParam);
    check("boot", rc, rc == CELL_OK);
    for (int i = 0; i < 500 && !boot.done; ++i)
        sys_timer_usleep(10000);
    check("boot completed", static_cast<int>(boot.result),
          boot.done && boot.result == CELL_OK && boot.userParam == kBootParam);

    // Making a descriptor does not open the file yet.
    CellSailDescriptor *descriptor ATTRIBUTE_PRXPTR = nullptr;
    rc = cellSailPlayerCreateDescriptor(&player, CELL_SAIL_STREAM_MP4, nullptr,
                                        "x-cell-fs:///dev_hdd0/video.mp4", &descriptor);
    check("create descriptor", rc, rc == CELL_OK && descriptor != nullptr);
    if (rc == CELL_OK) {
        const int type = cellSailDescriptorGetStreamType(descriptor);
        check("descriptor stream type", type, type == CELL_SAIL_STREAM_MP4);
        rc = cellSailPlayerDestroyDescriptor(&player, descriptor);
        check("destroy descriptor", rc, rc == CELL_OK);
    }

    rc = cellSailPlayerFinalize(&player);
    check("player finalize", rc, rc == CELL_OK);
    cellSailSoundAdapterFinalize(&soundAdapter);
    cellSailGraphicsAdapterFinalize(&graphicsAdapter);
    cellSysmoduleUnloadModule(CELL_SYSMODULE_SAIL);

    std::printf("SAIL_DONE failures=%d\n", failures);
    return failures != 0;
}
