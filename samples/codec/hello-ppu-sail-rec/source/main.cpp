// hello-ppu-sail-rec: boots a cellSail recorder with a composer (a muxer made
// of callbacks) registered for a user-defined stream type, then shuts down.
//
// Recorder calls that take a userParam are asynchronous.  Their result arrives
// in the notification callback, which this sample turns into a wait.
#include <cstdint>
#include <cstdio>
#include <malloc.h>

#include <cell/error.h>
#include <cell/sail.h>
#include <cell/sail_rec.h>
#include <cell/spurs.h>
#include <cell/sysmodule.h>
#include <sys/process.h>
#include <sys/spu.h>
#include <sys/timer.h>

SYS_PROCESS_PARAM(1001, 0x10000);

namespace {

constexpr uint64_t kBootParam = 0x5245434f52444552ULL; // any value: it comes back with the result

struct Completion {
    volatile bool done;
    volatile uint64_t result;
    volatile uint64_t userParam;
};

int failures;

void check(const char *what, int rc, bool ok)
{
    std::printf("[sail-rec] %-24s %08x %s\n", what, static_cast<unsigned>(rc), ok ? "ok" : "FAIL");
    if (!ok)
        ++failures;
}

void *allocate(void *, size_t boundary, size_t size) { return memalign(boundary, size); }
void release(void *, size_t, void *p) { free(p); }

void onEvent(void *arg, CellSailEvent event, uint64_t arg0, uint64_t arg1)
{
    std::printf("[sail-rec] event %u.%u  %llx %llx\n", static_cast<unsigned>(event.u32x2.major),
                static_cast<unsigned>(event.u32x2.minor),
                static_cast<unsigned long long>(arg0), static_cast<unsigned long long>(arg1));
    if (event.u32x2.major == CELL_SAIL_EVENT_RECORDER_CALL_COMPLETED
        && event.u32x2.minor == CELL_SAIL_RECORDER_CALL_BOOT) {
        auto *completion = static_cast<Completion *>(arg);
        completion->result = arg0;
        completion->userParam = arg1;
        completion->done = true;
    }
}

// The composer.  A real one writes the encoded units it is told about; every
// call that has a *NotifyCallCompleted counterpart must report its result.
CellSailComposer composer;

int makeup(void *) { return CELL_OK; }
int cleanup(void *) { return CELL_OK; }
void openStream(void *, void *, const char *) { cellSailComposerNotifyCallCompleted(&composer, CELL_OK); }
void closeStream(void *) { cellSailComposerNotifyCallCompleted(&composer, CELL_OK); }
void start(void *, const char *, uint32_t) { cellSailComposerNotifyCallCompleted(&composer, CELL_OK); }
void stop(void *, int) { cellSailComposerNotifyCallCompleted(&composer, CELL_OK); }
void cancel(void *) {}
void audioEnabled(void *, int, const CellSailComposerEsAudioParameter *) {}
void videoEnabled(void *, int, const CellSailComposerEsVideoParameter *) {}
int auOut(void *, int, int) { return CELL_OK; }
int endOfStream(void *, int) { return CELL_OK; }

// The feeders.  A real one hands out captured sound and pictures.
int noFrame(void *, CellSailFeederFrameInfo **) { return CELL_SAIL_ERROR_EMPTY; }
int frameReturned(void *, CellSailFeederFrameInfo *) { return CELL_OK; }

CellSailFeederAudio audioFeeder;
void audioOpen(void *, const CellSailAudioFormat *, uint64_t) { cellSailFeederAudioNotifyCallCompleted(&audioFeeder, CELL_OK); }
void audioClose(void *) { cellSailFeederAudioNotifyCallCompleted(&audioFeeder, CELL_OK); }
void audioStart(void *, uint64_t) { cellSailFeederAudioNotifyCallCompleted(&audioFeeder, CELL_OK); }
void audioStop(void *, uint64_t) { cellSailFeederAudioNotifyCallCompleted(&audioFeeder, CELL_OK); }
int audioGetFormat(void *, uint64_t, CellSailAudioFormat *) { return CELL_SAIL_ERROR_EMPTY; }

CellSailFeederVideo videoFeeder;
void videoOpen(void *, const CellSailVideoFormat *, uint64_t) { cellSailFeederVideoNotifyCallCompleted(&videoFeeder, CELL_OK); }
void videoClose(void *) { cellSailFeederVideoNotifyCallCompleted(&videoFeeder, CELL_OK); }
void videoStart(void *, uint64_t) { cellSailFeederVideoNotifyCallCompleted(&videoFeeder, CELL_OK); }
void videoStop(void *, uint64_t) { cellSailFeederVideoNotifyCallCompleted(&videoFeeder, CELL_OK); }
int videoGetFormat(void *, uint64_t, CellSailVideoFormat *) { return CELL_SAIL_ERROR_EMPTY; }

} // namespace

int main()
{
    int rc = cellSysmoduleLoadModule(CELL_SYSMODULE_SAIL);
    check("load player module", rc, rc == CELL_OK);
    rc = cellSysmoduleLoadModule(CELL_SYSMODULE_SAIL_REC);
    check("load recorder module", rc, rc == CELL_OK);

    CellSailMemAllocatorFuncs allocatorFuncs = { allocate, release };
    static CellSailMemAllocator allocator;
    rc = cellSailMemAllocatorInitialize(&allocator, &allocatorFuncs, nullptr);
    check("allocator", rc, rc == CELL_OK);

    // Unlike the player, the recorder needs a SPURS instance from the program.
    rc = cellSysmoduleLoadModule(CELL_SYSMODULE_SPURS);
    check("load SPURS module", rc, rc == CELL_OK);
    sysSpuInitialize(6, 0);
    static CellSpurs spurs __attribute__((aligned(CELL_SPURS_ALIGN)));
    CellSpursAttribute spursAttribute;
    rc = cellSpursAttributeInitialize(&spursAttribute, 2, 100, 1000, true);
    check("SPURS attribute", rc, rc == CELL_OK);
    rc = cellSpursInitializeWithAttribute(&spurs, &spursAttribute);
    check("SPURS initialize", rc, rc == CELL_OK);

    static Completion boot;
    static CellSailRecorder recorder;
    CellSailRecorderAttribute attribute = {};
    attribute.thisSize = sizeof(attribute);
    attribute.preset = CELL_SAIL_RECORDER_PRESET_AV_SYNC;
    attribute.maxAudioStreamNum = 1;
    attribute.maxVideoStreamNum = 1;
    attribute.timeScale = 90000;
    CellSailRecorderResource resource = {};
    resource.thisSize = sizeof(resource);
    resource.pSpurs = &spurs;
    rc = cellSailRecorderInitialize(&recorder, &allocator, onEvent, &boot, &attribute, &resource);
    check("recorder initialize", rc, rc == CELL_OK);
    if (rc != CELL_OK)
        return 1;

    CellSailComposerFuncs funcs = {};
    funcs.pMakeup = makeup;
    funcs.pCleanup = cleanup;
    funcs.pOpenStream = openStream;
    funcs.pCloseStream = closeStream;
    funcs.pStart = start;
    funcs.pStop = stop;
    funcs.pCancel = cancel;
    funcs.pEsAudioEnabled = audioEnabled;
    funcs.pEsVideoEnabled = videoEnabled;
    funcs.pEsAudioAuOut = auOut;
    funcs.pEsVideoAuOut = auOut;
    funcs.pEsAudioEos = endOfStream;
    funcs.pEsVideoEos = endOfStream;
    rc = cellSailComposerInitialize(&composer, &funcs, nullptr);
    check("composer initialize", rc, rc == CELL_OK);
    rc = cellSailRecorderRegisterComposer(&recorder, CELL_SAIL_STREAM_USER_DEFINED_0, &composer);
    check("register composer", rc, rc == CELL_OK);

    // Every stream the attribute allows needs a feeder before boot.
    CellSailFeederAudioFuncs audioFuncs = {};
    audioFuncs.pMakeup = makeup;
    audioFuncs.pCleanup = cleanup;
    audioFuncs.pOpen = audioOpen;
    audioFuncs.pClose = audioClose;
    audioFuncs.pStart = audioStart;
    audioFuncs.pStop = audioStop;
    audioFuncs.pCancel = cancel;
    audioFuncs.pGetFormat = audioGetFormat;
    audioFuncs.pCheckout = noFrame;
    audioFuncs.pCheckin = frameReturned;
    audioFuncs.pClear = cleanup;
    rc = cellSailFeederAudioInitialize(&audioFeeder, &audioFuncs, nullptr, nullptr);
    check("audio feeder", rc, rc == CELL_OK);
    rc = cellSailRecorderSetFeederAudio(&recorder, 0, &audioFeeder);
    check("set audio feeder", rc, rc == CELL_OK);

    CellSailFeederVideoFuncs videoFuncs = {};
    videoFuncs.pMakeup = makeup;
    videoFuncs.pCleanup = cleanup;
    videoFuncs.pOpen = videoOpen;
    videoFuncs.pClose = videoClose;
    videoFuncs.pStart = videoStart;
    videoFuncs.pStop = videoStop;
    videoFuncs.pCancel = cancel;
    videoFuncs.pGetFormat = videoGetFormat;
    videoFuncs.pCheckout = noFrame;
    videoFuncs.pCheckin = frameReturned;
    videoFuncs.pClear = cleanup;
    rc = cellSailFeederVideoInitialize(&videoFeeder, &videoFuncs, nullptr, nullptr);
    check("video feeder", rc, rc == CELL_OK);
    rc = cellSailRecorderSetFeederVideo(&recorder, 0, &videoFeeder);
    check("set video feeder", rc, rc == CELL_OK);

    rc = cellSailRecorderBoot(&recorder, kBootParam);
    check("boot", rc, rc == CELL_OK);
    for (int i = 0; i < 500 && !boot.done; ++i)
        sys_timer_usleep(10000);
    check("boot completed", static_cast<int>(boot.result),
          boot.done && boot.result == CELL_OK && boot.userParam == kBootParam);

    CellSailComposer *removed ATTRIBUTE_PRXPTR = nullptr;
    rc = cellSailRecorderUnregisterComposer(&recorder, CELL_SAIL_STREAM_USER_DEFINED_0, &removed);
    check("unregister composer", rc, rc == CELL_OK && removed == &composer);
    rc = cellSailRecorderFinalize(&recorder);
    check("recorder finalize", rc, rc == CELL_OK);
    rc = cellSailFeederAudioFinalize(&audioFeeder);
    check("audio feeder finalize", rc, rc == CELL_OK);
    rc = cellSailFeederVideoFinalize(&videoFeeder);
    check("video feeder finalize", rc, rc == CELL_OK);
    rc = cellSailComposerFinalize(&composer);
    check("composer finalize", rc, rc == CELL_OK);
    rc = cellSpursFinalize(&spurs);
    check("SPURS finalize", rc, rc == CELL_OK);

    cellSysmoduleUnloadModule(CELL_SYSMODULE_SAIL_REC);
    cellSysmoduleUnloadModule(CELL_SYSMODULE_SAIL);
    cellSysmoduleUnloadModule(CELL_SYSMODULE_SPURS);
    std::printf("SAIL_REC_DONE failures=%d\n", failures);
    return failures != 0;
}
