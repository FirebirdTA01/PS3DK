/* hello-ppu-padfilter - low-pass filter for pad motion sensors (libpadfilter).
 *
 * Part 1 filters a fixed, noisy signal with each of the three cutoffs and
 * checks the results, so it needs no controller.  Part 2 reads the motion
 * sensors of pad 0 for ten seconds and prints raw and filtered values.
 */
#include <stdint.h>
#include <stdio.h>

#include <cell/pad.h>
#include <cell/padfilter.h>
#include <sys/process.h>
#include <sys/timer.h>

SYS_PROCESS_PARAM(1001, 0x10000)

#define AXES        4
#define LIVE_POLLS  600     /* ten seconds at about 60 reads a second */

static const struct { int32_t cutoff; const char *name; } cutoffs[] = {
    { CELL_PADFILTER_IIR_CUTOFF_2ND_LPF_BT_050, "0.50" },
    { CELL_PADFILTER_IIR_CUTOFF_2ND_LPF_BT_020, "0.20" },
    { CELL_PADFILTER_IIR_CUTOFF_2ND_LPF_BT_010, "0.10" },
};

/* A sensor at 600 that jitters by +-40 on every other reading. */
static uint32_t noisy(int i) { return (i & 1) ? 640 : 560; }

static int check_signal(void)
{
    int failures = 0;

    for (unsigned c = 0; c < sizeof cutoffs / sizeof cutoffs[0]; c++) {
        CellPadFilterIIRSos sos;
        uint32_t low = 1023, high = 0;

        if (cellPadFilterIIRInit(&sos, cutoffs[c].cutoff) != CELL_PADFILTER_OK) {
            printf("PADFILTER_FAIL init %s\n", cutoffs[c].name);
            failures++;
            continue;
        }
        for (int i = 0; i < 200; i++) {
            uint32_t out = cellPadFilterIIRFilter(&sos, noisy(i));
            if (i < 100)            /* let the start-up transient settle */
                continue;
            if (out < low)  low = out;
            if (out > high) high = out;
        }
        printf("cutoff %s: input 560..640, filtered %u..%u\n",
               cutoffs[c].name, (unsigned)low, (unsigned)high);
        if (low < 595 || high > 605) {
            printf("PADFILTER_FAIL cutoff %s did not smooth the signal\n",
                   cutoffs[c].name);
            failures++;
        }
    }

    CellPadFilterIIRSos unused;
    if (cellPadFilterIIRInit(&unused, 3) !=
        (int32_t)CELL_PADFILTER_ERROR_INVALID_PARAMETER) {
        printf("PADFILTER_FAIL an unknown cutoff was accepted\n");
        failures++;
    }
    return failures;
}

static void read_sensors(void)
{
    static const char axis_name[AXES] = { 'X', 'Y', 'Z', 'G' };
    CellPadFilterIIRSos sos[AXES];
    int shown = 0;

    if (cellPadInit(1) != CELL_PAD_OK) {
        printf("cellPadInit failed; skipping the live part\n");
        return;
    }
    cellPadSetPortSetting(0, CELL_PAD_SETTING_SENSOR_ON);
    for (int a = 0; a < AXES; a++)
        cellPadFilterIIRInit(&sos[a], CELL_PADFILTER_IIR_CUTOFF_2ND_LPF_BT_010);

    for (int i = 0; i < LIVE_POLLS; i++) {
        CellPadData data;
        sys_timer_usleep(16667);
        /* len is 0 when nothing new arrived since the last read */
        if (cellPadGetData(0, &data) != CELL_PAD_OK ||
            data.len <= CELL_PAD_BTN_OFFSET_SENSOR_G)
            continue;
        int show = shown++ % 60 == 0;
        for (int a = 0; a < AXES; a++) {
            uint32_t raw = data.button[CELL_PAD_BTN_OFFSET_SENSOR_X + a];
            uint32_t out = cellPadFilterIIRFilter(&sos[a], raw);
            if (show)
                printf("%c raw %4u filtered %4u%s", axis_name[a], (unsigned)raw,
                       (unsigned)out, a == AXES - 1 ? "\n" : "   ");
        }
    }
    if (shown == 0)
        printf("no motion sensor data from pad 0\n");
    cellPadEnd();
}

int main(void)
{
    int failures = check_signal();

    if (failures == 0)
        printf("PADFILTER_OK\n");
    read_sensors();
    printf("PADFILTER_DONE failures=%d\n", failures);
    return failures != 0;
}
