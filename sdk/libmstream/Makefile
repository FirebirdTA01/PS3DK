# libmstream (MultiStream audio mixer), PPU, both data models.
#
# Archives:
#   make thread  build-thread*/libmstream_thread.a: the SPU-thread scheduler
#                (ms_sched_thread.c) with the SPU worker (spu/ms_worker.c)
#                embedded through ms_worker_image.S.
#   make spurs   build-spurs*/libmstream_spurs.a: the SPURS scheduler
#                (ms_sched_spurs.c) with the worker built as a SPURS task
#                (-DMS_WORKER_SPURS), embedded through ms_worker_task_image.S.
#   make dev     build-dev*/libmstream_ppudev.a: the PPU-only development
#                backend (ms_ppu_dev.c, -DMS_PPU_DEV_BACKEND), for bring-up and
#                local testing only; never installed.
# Effects:
#   make effects build-effects/mstream_dsp_<name>.pic: the ready-made effects
#                (effects/), position-independent SPU programs, and the same as
#                objects to link (build-effects*/mstream_dsp_<name>.ppu.o).

CROSS    ?= powerpc64-ps3-elf-
CC       := $(CROSS)gcc
AR       := $(CROSS)ar
RANLIB   := $(CROSS)ranlib
SPU_CC   ?= spu-elf-gcc
PS3DEV   ?= $(error PS3DEV is not set - run: source scripts/env.sh)
PS3DK    ?= $(PS3DEV)/ps3dk
CFLAGS   := -O2 -Wall -Wextra -Werror \
            -mcpu=cell -std=c11 \
            -I../include -I$(PS3DK)/ppu/include
DEPFLAGS := -MMD -MP
ARFLAGS  := rcs

# The worker: the render half (ms_render.c) and the job loop, one SPU ELF.
SPU_DIR     := build-spu
SPU_ELF     := $(SPU_DIR)/ms_worker.elf
# Built against the in-tree SPU libraries (sdk/Makefile orders libsputhread and
# libspurs_task first), so a clean prefix needs nothing installed beforehand.
# The SPU headers come before ../include, whose sys/spu_thread.h is the PPU one.
SPU_CFLAGS  := -Os -Wall -Wextra -Werror -std=c11 -ffp-contract=off -ffunction-sections -fdata-sections \
               -I. -I../libsputhread/include -I../libspurs_task/include -I../include-spu -I../include \
               -I$(PS3DK)/spu/include
SPU_LDFLAGS := -Wl,--gc-sections -L../libsputhread/build -lsputhread -lm
TASK_ELF     := $(SPU_DIR)/ms_worker_task.elf
TASK_LDFLAGS := -nostartfiles -Wl,-T,../libspurs_task/scripts/spurs_task.ld -Wl,--gc-sections \
                -L../libspurs_task/build -L../libsputhread/build -lspurs_task -lsputhread -lm

CORE_SRCS   := ms_core.c ms_dsp.c ms_fx_plan.c ms_mix.c ms_render.c ms_adpcm.c ms_fft.c ms_api.c ms_core_api.c ms_dsp_api.c ms_route_api.c ms_env_api.c ms_priority_api.c ms_sulpha_api.c ms_eq_api.c ms_fxlib_api.c ms_lock.c ms_port.c
DEV_SRCS    := $(CORE_SRCS) ms_ppu_dev.c
THREAD_SRCS := $(CORE_SRCS) ms_sched_spu.c ms_sched_thread.c
SPURS_SRCS  := $(CORE_SRCS) ms_sched_spu.c ms_sched_spurs.c

DEV_OBJ_DIR      := build-dev
DEV_LP64_OBJ_DIR := build-dev-lp64
DEV_ARCHIVE      := $(DEV_OBJ_DIR)/libmstream_ppudev.a
DEV_LP64_ARCHIVE := $(DEV_LP64_OBJ_DIR)/libmstream_ppudev.a
DEV_OBJS         := $(patsubst %.c,$(DEV_OBJ_DIR)/%.o,$(DEV_SRCS))
DEV_LP64_OBJS    := $(patsubst %.c,$(DEV_LP64_OBJ_DIR)/%.o,$(DEV_SRCS))

THR_OBJ_DIR      := build-thread
THR_LP64_OBJ_DIR := build-thread-lp64
THR_ARCHIVE      := $(THR_OBJ_DIR)/libmstream_thread.a
THR_LP64_ARCHIVE := $(THR_LP64_OBJ_DIR)/libmstream_thread.a
THR_OBJS         := $(patsubst %.c,$(THR_OBJ_DIR)/%.o,$(THREAD_SRCS)) $(THR_OBJ_DIR)/ms_worker_image.o
THR_LP64_OBJS    := $(patsubst %.c,$(THR_LP64_OBJ_DIR)/%.o,$(THREAD_SRCS)) $(THR_LP64_OBJ_DIR)/ms_worker_image.o

SPR_OBJ_DIR      := build-spurs
SPR_LP64_OBJ_DIR := build-spurs-lp64
SPR_ARCHIVE      := $(SPR_OBJ_DIR)/libmstream_spurs.a
SPR_LP64_ARCHIVE := $(SPR_LP64_OBJ_DIR)/libmstream_spurs.a
SPR_OBJS         := $(patsubst %.c,$(SPR_OBJ_DIR)/%.o,$(SPURS_SRCS)) $(SPR_OBJ_DIR)/ms_worker_task_image.o
SPR_LP64_OBJS    := $(patsubst %.c,$(SPR_LP64_OBJ_DIR)/%.o,$(SPURS_SRCS)) $(SPR_LP64_OBJ_DIR)/ms_worker_task_image.o

EFFECTS          := $(basename $(notdir $(wildcard effects/mstream_dsp_*.c)))
EFF_DIR          := build-effects
EFF_LP64_DIR     := build-effects-lp64
EFF_PICS         := $(patsubst %,$(EFF_DIR)/%.pic,$(EFFECTS))
EFF_OBJS         := $(patsubst %,$(EFF_DIR)/%.ppu.o,$(EFFECTS))
EFF_LP64_OBJS    := $(patsubst %,$(EFF_LP64_DIR)/%.ppu.o,$(EFFECTS))
# An effect has no start-up code and no library: the mixer loads it into a page
# of 12 KiB and calls its entry point.
EFF_CFLAGS       := -O2 -Wall -Wextra -Werror -std=c11 -fpic -I. -I../include-spu
EFF_LDFLAGS      := -fpic -nostartfiles -nostdlib -Wl,-entry=DSPPlugInSetup -s

.PHONY: all dev thread spurs effects install clean
all: thread spurs effects
effects: $(EFF_PICS) $(EFF_OBJS) $(EFF_LP64_OBJS)

# The SPU object is kept: without this, make removes it as an intermediate file
# and the next run would build the images again.
.SECONDARY: $(patsubst %,$(EFF_DIR)/%.spu.o,$(EFFECTS))
$(EFF_DIR)/%.spu.o: effects/%.c | $(EFF_DIR)
	$(SPU_CC) $(EFF_CFLAGS) $(DEPFLAGS) -c -o $@ $<
$(EFF_DIR)/%.pic: $(EFF_DIR)/%.spu.o
	$(SPU_CC) $(EFF_LDFLAGS) -o $@ $<
$(EFF_DIR)/%.ppu.o: ms_effect_image.S $(EFF_DIR)/%.pic
	$(CC) -c -DEFFECT=$* -Wa,-I$(EFF_DIR) -o $@ $<
$(EFF_LP64_DIR)/%.ppu.o: ms_effect_image.S $(EFF_DIR)/%.pic | $(EFF_LP64_DIR)
	$(CC) -mlp64 -c -DEFFECT=$* -Wa,-I$(EFF_DIR) -o $@ $<

dev: $(DEV_ARCHIVE) $(DEV_LP64_ARCHIVE)
thread: $(THR_ARCHIVE) $(THR_LP64_ARCHIVE)
spurs: $(SPR_ARCHIVE) $(SPR_LP64_ARCHIVE)

$(DEV_ARCHIVE): $(DEV_OBJS)
$(DEV_LP64_ARCHIVE): $(DEV_LP64_OBJS)
$(THR_ARCHIVE): $(THR_OBJS)
$(THR_LP64_ARCHIVE): $(THR_LP64_OBJS)
$(SPR_ARCHIVE): $(SPR_OBJS)
$(SPR_LP64_ARCHIVE): $(SPR_LP64_OBJS)
$(DEV_ARCHIVE) $(DEV_LP64_ARCHIVE) $(THR_ARCHIVE) $(THR_LP64_ARCHIVE) $(SPR_ARCHIVE) $(SPR_LP64_ARCHIVE):
	rm -f $@
	$(AR) $(ARFLAGS) $@ $^
	$(RANLIB) $@

$(DEV_OBJ_DIR)/%.o: %.c | $(DEV_OBJ_DIR)
	$(CC) $(CFLAGS) -DMS_PPU_DEV_BACKEND $(DEPFLAGS) -c -o $@ $<
$(DEV_LP64_OBJ_DIR)/%.o: %.c | $(DEV_LP64_OBJ_DIR)
	$(CC) $(CFLAGS) -mlp64 -DMS_PPU_DEV_BACKEND $(DEPFLAGS) -c -o $@ $<
$(THR_OBJ_DIR)/%.o: %.c | $(THR_OBJ_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) -c -o $@ $<
$(THR_LP64_OBJ_DIR)/%.o: %.c | $(THR_LP64_OBJ_DIR)
	$(CC) $(CFLAGS) -mlp64 $(DEPFLAGS) -c -o $@ $<
$(SPR_OBJ_DIR)/%.o: %.c | $(SPR_OBJ_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) -c -o $@ $<
$(SPR_LP64_OBJ_DIR)/%.o: %.c | $(SPR_LP64_OBJ_DIR)
	$(CC) $(CFLAGS) -mlp64 $(DEPFLAGS) -c -o $@ $<

# Each worker is compiled to objects with compiler-generated dependency files
# (-MMD -MP: every header it reaches, transitively, including the SPU and shared
# SPURS headers) and then linked, so it relinks when any of them, the runtime
# archive or the task linker script changes; the image objects and all four
# archives follow.
SPU_THR_OBJS  := $(SPU_DIR)/thread/ms_worker.o $(SPU_DIR)/thread/ms_render.o $(SPU_DIR)/thread/ms_adpcm.o $(SPU_DIR)/thread/ms_fft.o
SPU_TASK_OBJS := $(SPU_DIR)/task/ms_worker.o $(SPU_DIR)/task/ms_render.o $(SPU_DIR)/task/ms_adpcm.o $(SPU_DIR)/task/ms_fft.o
# The workers with effects, for applications that ask for effect pages (ms_fx.h).
FX_ELF        := $(SPU_DIR)/ms_fx_worker.elf
FX_TASK_ELF   := $(SPU_DIR)/ms_fx_worker_task.elf
# fails the link when too little is left for the effects' stack
FX_ROOM       := spu/ms_fx_room.ld
FX_THR_OBJS   := $(patsubst %,$(SPU_DIR)/fx-thread/%.o,ms_worker ms_fx_render ms_render ms_adpcm ms_fft)
FX_TASK_OBJS  := $(patsubst %,$(SPU_DIR)/fx-task/%.o,ms_worker ms_fx_render ms_render ms_adpcm ms_fft)

$(SPU_DIR)/fx-thread/ms_worker.o: spu/ms_worker.c | $(SPU_DIR)/fx-thread
	$(SPU_CC) $(SPU_CFLAGS) -DMS_FX_WORKER $(DEPFLAGS) -c -o $@ $<
$(SPU_DIR)/fx-thread/%.o: %.c | $(SPU_DIR)/fx-thread
	$(SPU_CC) $(SPU_CFLAGS) -DMS_FX_WORKER $(DEPFLAGS) -c -o $@ $<
$(SPU_DIR)/fx-task/ms_worker.o: spu/ms_worker.c | $(SPU_DIR)/fx-task
	$(SPU_CC) $(SPU_CFLAGS) -DMS_FX_WORKER -DMS_WORKER_SPURS $(DEPFLAGS) -c -o $@ $<
$(SPU_DIR)/fx-task/%.o: %.c | $(SPU_DIR)/fx-task
	$(SPU_CC) $(SPU_CFLAGS) -DMS_FX_WORKER -DMS_WORKER_SPURS $(DEPFLAGS) -c -o $@ $<
$(FX_ELF): $(FX_THR_OBJS) $(FX_ROOM) ../libsputhread/build/libsputhread.a | $(SPU_DIR)
	$(SPU_CC) $(SPU_CFLAGS) -o $@ $(FX_THR_OBJS) $(FX_ROOM) $(SPU_LDFLAGS)
$(FX_TASK_ELF): $(FX_TASK_OBJS) $(FX_ROOM) ../libspurs_task/build/libspurs_task.a ../libspurs_task/scripts/spurs_task.ld | $(SPU_DIR)
	$(SPU_CC) $(SPU_CFLAGS) -o $@ $(FX_TASK_OBJS) $(FX_ROOM) $(TASK_LDFLAGS)

$(SPU_DIR)/thread/ms_worker.o: spu/ms_worker.c | $(SPU_DIR)/thread
	$(SPU_CC) $(SPU_CFLAGS) $(DEPFLAGS) -c -o $@ $<
$(SPU_DIR)/thread/ms_render.o: ms_render.c | $(SPU_DIR)/thread
	$(SPU_CC) $(SPU_CFLAGS) $(DEPFLAGS) -c -o $@ $<
$(SPU_DIR)/thread/ms_adpcm.o: ms_adpcm.c | $(SPU_DIR)/thread
	$(SPU_CC) $(SPU_CFLAGS) $(DEPFLAGS) -c -o $@ $<
$(SPU_DIR)/thread/ms_fft.o: ms_fft.c | $(SPU_DIR)/thread
	$(SPU_CC) $(SPU_CFLAGS) $(DEPFLAGS) -c -o $@ $<
$(SPU_DIR)/task/ms_worker.o: spu/ms_worker.c | $(SPU_DIR)/task
	$(SPU_CC) $(SPU_CFLAGS) -DMS_WORKER_SPURS $(DEPFLAGS) -c -o $@ $<
$(SPU_DIR)/task/ms_render.o: ms_render.c | $(SPU_DIR)/task
	$(SPU_CC) $(SPU_CFLAGS) -DMS_WORKER_SPURS $(DEPFLAGS) -c -o $@ $<
$(SPU_DIR)/task/ms_adpcm.o: ms_adpcm.c | $(SPU_DIR)/task
	$(SPU_CC) $(SPU_CFLAGS) -DMS_WORKER_SPURS $(DEPFLAGS) -c -o $@ $<
$(SPU_DIR)/task/ms_fft.o: ms_fft.c | $(SPU_DIR)/task
	$(SPU_CC) $(SPU_CFLAGS) -DMS_WORKER_SPURS $(DEPFLAGS) -c -o $@ $<

$(SPU_ELF): $(SPU_THR_OBJS) ../libsputhread/build/libsputhread.a | $(SPU_DIR)
	$(SPU_CC) $(SPU_CFLAGS) -o $@ $(SPU_THR_OBJS) $(SPU_LDFLAGS)

$(TASK_ELF): $(SPU_TASK_OBJS) ../libspurs_task/build/libspurs_task.a ../libspurs_task/scripts/spurs_task.ld | $(SPU_DIR)
	$(SPU_CC) $(SPU_CFLAGS) -o $@ $(SPU_TASK_OBJS) $(TASK_LDFLAGS)

# Built by their own Makefiles (sdk/Makefile orders them first); these rules only
# cover a standalone `make` here on a fresh tree.
../libsputhread/build/libsputhread.a:
	$(MAKE) -C ../libsputhread
../libspurs_task/build/libspurs_task.a:
	$(MAKE) -C ../libspurs_task

$(THR_OBJ_DIR)/ms_worker_image.o: ms_worker_image.S $(SPU_ELF) $(FX_ELF) | $(THR_OBJ_DIR)
	$(CC) -c -Wa,-I$(SPU_DIR) -o $@ $<
$(THR_LP64_OBJ_DIR)/ms_worker_image.o: ms_worker_image.S $(SPU_ELF) $(FX_ELF) | $(THR_LP64_OBJ_DIR)
	$(CC) -mlp64 -c -Wa,-I$(SPU_DIR) -o $@ $<

$(SPR_OBJ_DIR)/ms_worker_task_image.o: ms_worker_task_image.S $(TASK_ELF) $(FX_TASK_ELF) | $(SPR_OBJ_DIR)
	$(CC) -c -Wa,-I$(SPU_DIR) -o $@ $<
$(SPR_LP64_OBJ_DIR)/ms_worker_task_image.o: ms_worker_task_image.S $(TASK_ELF) $(FX_TASK_ELF) | $(SPR_LP64_OBJ_DIR)
	$(CC) -mlp64 -c -Wa,-I$(SPU_DIR) -o $@ $<

$(DEV_OBJ_DIR) $(DEV_LP64_OBJ_DIR) $(THR_OBJ_DIR) $(THR_LP64_OBJ_DIR) $(SPR_OBJ_DIR) $(SPR_LP64_OBJ_DIR) $(SPU_DIR) $(SPU_DIR)/thread $(SPU_DIR)/task $(SPU_DIR)/fx-thread $(SPU_DIR)/fx-task $(EFF_DIR) $(EFF_LP64_DIR):
	@mkdir -p $@

# The four names applications link (-lmstreamThreadAT3, -lmstreamSPURSAT3,
# -lmstreamThreadMP3, -lmstreamSPURSMP3).  The AT3 and MP3 names hold the same
# archive until the decoders exist: PCM streams only (docs/sdk/libmstream.md).
INSTALL_LIB      := $(PS3DK)/ppu/lib
INSTALL_LIB_LP64 := $(PS3DK)/ppu/lib/lp64

install: $(THR_ARCHIVE) $(THR_LP64_ARCHIVE) $(SPR_ARCHIVE) $(SPR_LP64_ARCHIVE) effects
	@install -d $(INSTALL_LIB)/pic/multistream $(INSTALL_LIB_LP64)/pic/multistream
	@install -m 0644 $(EFF_PICS) $(EFF_OBJS) $(INSTALL_LIB)/pic/multistream/
	@install -m 0644 $(EFF_PICS) $(EFF_LP64_OBJS) $(INSTALL_LIB_LP64)/pic/multistream/
	@for codec in AT3 MP3; do \
	    install -m 0644 $(THR_ARCHIVE) $(INSTALL_LIB)/libmstreamThread$$codec.a || exit 1; \
	    install -m 0644 $(SPR_ARCHIVE) $(INSTALL_LIB)/libmstreamSPURS$$codec.a || exit 1; \
	    install -m 0644 $(THR_LP64_ARCHIVE) $(INSTALL_LIB_LP64)/libmstreamThread$$codec.a || exit 1; \
	    install -m 0644 $(SPR_LP64_ARCHIVE) $(INSTALL_LIB_LP64)/libmstreamSPURS$$codec.a || exit 1; \
	done
	@echo "installed libmstream{Thread,SPURS}{AT3,MP3}.a (ILP32 + LP64) under $(PS3DK)/ppu/lib, $(words $(EFFECTS)) effects under pic/multistream"

clean:
	rm -rf $(DEV_OBJ_DIR) $(DEV_LP64_OBJ_DIR) $(THR_OBJ_DIR) $(THR_LP64_OBJ_DIR) $(SPR_OBJ_DIR) $(SPR_LP64_OBJ_DIR) $(SPU_DIR) $(EFF_DIR) $(EFF_LP64_DIR)

-include $(DEV_OBJS:.o=.d) $(DEV_LP64_OBJS:.o=.d) $(THR_OBJS:.o=.d) $(THR_LP64_OBJS:.o=.d) $(SPR_OBJS:.o=.d) $(SPR_LP64_OBJS:.o=.d) \
         $(SPU_THR_OBJS:.o=.d) $(SPU_TASK_OBJS:.o=.d) $(FX_THR_OBJS:.o=.d) $(FX_TASK_OBJS:.o=.d) \
         $(patsubst %,$(EFF_DIR)/%.spu.d,$(EFFECTS))
