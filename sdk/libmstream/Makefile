# libmstream (MultiStream audio mixer), PPU, both data models.
#
# Archives (none installed yet):
#   make thread  build-thread*/libmstream_thread.a: the SPU-thread scheduler
#                (ms_sched_thread.c) with the SPU worker (spu/ms_worker.c)
#                embedded through ms_worker_image.S.
#   make spurs   build-spurs*/libmstream_spurs.a: the SPURS scheduler
#                (ms_sched_spurs.c) with the worker built as a SPURS task
#                (-DMS_WORKER_SPURS), embedded through ms_worker_task_image.S.
#   make dev     build-dev*/libmstream_ppudev.a: the PPU-only development
#                backend (ms_ppu_dev.c, -DMS_PPU_DEV_BACKEND), for bring-up and
#                local testing only; never installed.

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
SPU_CFLAGS  := -Os -Wall -Wextra -Werror -std=c11 -ffunction-sections -fdata-sections \
               -I$(PS3DK)/spu/include
SPU_LDFLAGS := -Wl,--gc-sections -L$(PS3DK)/spu/lib -lsputhread
TASK_ELF     := $(SPU_DIR)/ms_worker_task.elf
TASK_LDFLAGS := -nostartfiles -Wl,-T,$(PS3DK)/spu/ldscripts/spurs_task.ld -Wl,--gc-sections -L$(PS3DK)/spu/lib -lspurs_task

CORE_SRCS   := ms_core.c ms_mix.c ms_render.c ms_api.c ms_core_api.c ms_port.c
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

.PHONY: all dev thread spurs install clean
all: thread spurs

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

$(SPU_ELF): spu/ms_worker.c ms_render.c ms_job.h ms_voice.h | $(SPU_DIR)
	$(SPU_CC) $(SPU_CFLAGS) -o $@ spu/ms_worker.c ms_render.c $(SPU_LDFLAGS)

$(TASK_ELF): spu/ms_worker.c ms_render.c ms_job.h ms_voice.h | $(SPU_DIR)
	$(SPU_CC) $(SPU_CFLAGS) -DMS_WORKER_SPURS -o $@ spu/ms_worker.c ms_render.c $(TASK_LDFLAGS)

$(THR_OBJ_DIR)/ms_worker_image.o: ms_worker_image.S $(SPU_ELF) | $(THR_OBJ_DIR)
	$(CC) -c -Wa,-I$(SPU_DIR) -o $@ $<
$(THR_LP64_OBJ_DIR)/ms_worker_image.o: ms_worker_image.S $(SPU_ELF) | $(THR_LP64_OBJ_DIR)
	$(CC) -mlp64 -c -Wa,-I$(SPU_DIR) -o $@ $<

$(SPR_OBJ_DIR)/ms_worker_task_image.o: ms_worker_task_image.S $(TASK_ELF) | $(SPR_OBJ_DIR)
	$(CC) -c -Wa,-I$(SPU_DIR) -o $@ $<
$(SPR_LP64_OBJ_DIR)/ms_worker_task_image.o: ms_worker_task_image.S $(TASK_ELF) | $(SPR_LP64_OBJ_DIR)
	$(CC) -mlp64 -c -Wa,-I$(SPU_DIR) -o $@ $<

$(DEV_OBJ_DIR) $(DEV_LP64_OBJ_DIR) $(THR_OBJ_DIR) $(THR_LP64_OBJ_DIR) $(SPR_OBJ_DIR) $(SPR_LP64_OBJ_DIR) $(SPU_DIR):
	@mkdir -p $@

install:
	@echo "libmstream: not installed yet (pending the console checks of both adapters)"

clean:
	rm -rf $(DEV_OBJ_DIR) $(DEV_LP64_OBJ_DIR) $(THR_OBJ_DIR) $(THR_LP64_OBJ_DIR) $(SPR_OBJ_DIR) $(SPR_LP64_OBJ_DIR) $(SPU_DIR)

-include $(DEV_OBJS:.o=.d) $(DEV_LP64_OBJS:.o=.d) $(THR_OBJS:.o=.d) $(THR_LP64_OBJS:.o=.d) $(SPR_OBJS:.o=.d) $(SPR_LP64_OBJS:.o=.d)
