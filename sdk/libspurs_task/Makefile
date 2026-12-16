# sdk/libspurs_task/Makefile — SPU-side Spurs task runtime.
#
#   libspurs_task.a    → $(SPU_PREFIX)/spu-elf/lib/ (canonical)
#                   → $(PS3DK)/spu/lib/           (compatibility mirror)
#   spurs_task.ld      → $(PS3DK)/spu/ldscripts/
#   cell/spurs/spu_task.h → $(PS3DK)/spu/include/cell/spurs/
#
# Built with spu-elf-gcc.  Minimal deps - only depends on stdint.h
# and spu_intrinsics.h, both ships with the upstream SPU toolchain.

PS3DEV     ?= $(error PS3DEV is not set — run: source scripts/env.sh)
PS3DK      ?= $(PS3DEV)/ps3dk
SPU_PREFIX ?= $(PS3DEV)/spu

INSTALL_LIB := $(SPU_PREFIX)/spu-elf/lib
INSTALL_LIB_MIRROR := $(PS3DK)/spu/lib
INSTALL_LDS := $(PS3DK)/spu/ldscripts
INSTALL_INC := $(PS3DK)/spu/include

override CC := spu-elf-gcc
AR      := spu-elf-ar

CFLAGS  := -O2 -ffunction-sections -Wall -Wextra -fno-exceptions -ffreestanding \
           -falign-functions=8 -mno-branch-hints \
           -fno-schedule-insns2 \
           -Iinclude -I../include -I../include-spu -I../libsputhread/include
SFLAGS  := -Wall

# -fno-schedule-insns2 disables GCC's post-RA instruction scheduler.
# SPU GCC's scheduler over-pads around indirect calls (`bisl`) — for a
# 6-instruction body containing a single indirect call it inserts ~32
# NOPs around the call site, bloating bodies 4-5x.  The platform ABI
# was built with the same flag (compare emitted sizes vs the
# disassembled libspurs.a object files) — keeping it ensures we match
# their function sizes byte-for-byte where the rest of the code lines
# up.

BUILD   := build
OBJS    := $(BUILD)/crt_spurs_task.o \
           $(BUILD)/spurs_task_main.o \
           $(BUILD)/spurs_task_exit.o \
           $(BUILD)/spurs_task_runtime.o \
           $(BUILD)/spurs_module_runtime.o \
           $(BUILD)/spurs_can_call_block_wait.o \
           $(BUILD)/spurs_get_workload_flag.o \
           $(BUILD)/spurs_send_workload_signal.o \
           $(BUILD)/spurs_send_signal.o \
           $(BUILD)/spurs_semaphore_p.o \
           $(BUILD)/spurs_semaphore_v.o \
           $(BUILD)/spurs_event_flag.o \
           $(BUILD)/spurs_queue.o \
           $(BUILD)/spurs_lfqueue.o \
           $(BUILD)/spurs_control.o \
           $(BUILD)/spurs_create_task.o \
           $(BUILD)/spurs_barrier.o \
           $(BUILD)/spurs_ls_pattern.o \
           $(BUILD)/spurs_post_event.o \
           $(BUILD)/spurs_exit_code.o \
           $(BUILD)/spurs_task2.o \
           $(BUILD)/spurs_task_services2.o \
           $(BUILD)/spurs_kernel_services.o \
           $(BUILD)/spurs_trace.o \
           $(BUILD)/spurs_compat_entries.o \
           $(BUILD)/spurs_job_chain_ctl.o \
           $(BUILD)/spurs_jobbin2_param.o \
           $(BUILD)/spurs_job_memory_check.o

LIB     := $(BUILD)/libspurs_task.a
RUNTIME_LIB := $(BUILD)/libspurs_task_runtime.a
RUNTIME_OBJS := $(filter-out $(BUILD)/crt_spurs_task.o,$(OBJS))
COMMON_LIB := $(BUILD)/libspurs.a
# Canonical services only. GCC selects startup and the task entry adapter
# through the specialized runtime; neither belongs in this archive.
COMMON_OBJS := $(BUILD)/spu_guid.o \
               $(BUILD)/spurs_main.o \
               $(BUILD)/spurs_task_exit.o \
               $(BUILD)/spurs_task_runtime.o \
               $(BUILD)/spurs_module_runtime.o \
               $(BUILD)/spurs_can_call_block_wait.o \
               $(BUILD)/spurs_get_workload_flag.o \
               $(BUILD)/spurs_send_workload_signal.o \
               $(BUILD)/spurs_send_signal.o \
               $(BUILD)/spurs_semaphore_p.o \
               $(BUILD)/spurs_semaphore_v.o \
               $(BUILD)/spurs_event_flag.o \
               $(BUILD)/spurs_queue.o \
               $(BUILD)/spurs_lfqueue.o \
               $(BUILD)/spurs_control.o \
               $(BUILD)/spurs_create_task.o \
               $(BUILD)/spurs_barrier.o \
               $(BUILD)/spurs_ls_pattern.o \
               $(BUILD)/spurs_post_event.o \
               $(BUILD)/spurs_exit_code.o \
               $(BUILD)/spurs_task2.o \
               $(BUILD)/spurs_task_services2.o \
               $(BUILD)/spurs_kernel_services.o \
               $(BUILD)/spurs_trace.o \
               $(BUILD)/spurs_compat_entries.o \
               $(BUILD)/spurs_job_chain_ctl.o \
               $(BUILD)/spurs_jobbin2_param.o \
               $(BUILD)/spurs_job_memory_check.o

.PHONY: all install clean

all: $(LIB) $(RUNTIME_LIB) $(COMMON_LIB)

$(LIB): $(OBJS)
	@echo "  AR    $(notdir $@)"
	@$(AR) rcs $@ $(OBJS)

$(RUNTIME_LIB): $(RUNTIME_OBJS)
	@echo "  AR    $(notdir $@)"
	@$(AR) rcs $@ $(RUNTIME_OBJS)

$(COMMON_LIB): $(COMMON_OBJS)
	@echo "  AR    $(notdir $@)"
	@$(AR) rcs $@ $(COMMON_OBJS)

$(BUILD)/%.o: src/%.c | $(BUILD)
	@echo "  CC    $(notdir $<)"
	@$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%.o: src/%.S | $(BUILD)
	@echo "  AS    $(notdir $<)"
	@$(CC) $(SFLAGS) -c $< -o $@

$(BUILD):
	@mkdir -p $@

install: $(LIB) $(RUNTIME_LIB) $(COMMON_LIB)
	@install -d $(INSTALL_LIB) $(INSTALL_LIB_MIRROR) $(INSTALL_LDS) $(INSTALL_INC)/cell/spurs
	@install -m 0644 $(LIB) $(INSTALL_LIB)/libspurs_task.a
	@install -m 0644 $(LIB) $(INSTALL_LIB_MIRROR)/libspurs_task.a
	@install -m 0644 $(RUNTIME_LIB) $(INSTALL_LIB)/libspurs_task_runtime.a
	@install -m 0644 $(RUNTIME_LIB) $(INSTALL_LIB_MIRROR)/libspurs_task_runtime.a
	@install -m 0644 $(COMMON_LIB) $(INSTALL_LIB)/libspurs.a
	@install -m 0644 $(COMMON_LIB) $(INSTALL_LIB_MIRROR)/libspurs.a
	@install -m 0644 $(BUILD)/crt_spurs_task.o $(INSTALL_LIB)/spurs_task.o
	@install -m 0644 $(BUILD)/crt_spurs_task.o $(INSTALL_LIB_MIRROR)/spurs_task.o
	@echo "  lib   libspurs_task.a"
	@install -m 0644 scripts/spurs_task.ld $(INSTALL_LDS)/spurs_task.ld
	@install -m 0644 scripts/spurs_task.ld $(INSTALL_LIB)/spurs_task.ld
	@echo "  ld    spurs_task.ld"
	@install -m 0644 include/cell/spurs/spu_task.h $(INSTALL_INC)/cell/spurs/spu_task.h
	@echo "  header cell/spurs/spu_task.h (forwarder)"
	@install -m 0644 include/cell/spurs/task.h $(INSTALL_INC)/cell/spurs/task.h
	@echo "  header cell/spurs/task.h (canonical)"
	@install -m 0644 ../include/cell/spurs/task_types.h $(INSTALL_INC)/cell/spurs/task_types.h
	@echo "  header cell/spurs/task_types.h"
	@install -m 0644 ../include/cell/spurs/common.h $(INSTALL_INC)/cell/spurs/common.h
	@echo "  header cell/spurs/common.h"
	@install -m 0644 ../include/cell/spurs/semaphore.h $(INSTALL_INC)/cell/spurs/semaphore.h
	@echo "  header cell/spurs/semaphore.h"

clean:
	@rm -rf $(BUILD)
