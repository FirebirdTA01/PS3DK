# sdk/libedgezlib/Makefile -- raw deflate compression on the SPUs
# (<edge/zlib/edgezlib_ppu.h>, <edge/zlib/edgezlib_spu.h>).
#
# Outputs:
#   PPU libedgezlib.a -> $(PS3DK)/ppu/lib/ and $(PS3DK)/ppu/lib/lp64/
#       queues and tasks; carries the two SPURS task images
#   SPU libedgezlib.a -> $(PS3DK)/spu/lib/ and $(PS3DK)/spu/lib/pic/
#       the same work for SPU programs, and adding to the queues from there

CROSS      ?= powerpc64-ps3-elf-
PPU_CC     := $(CROSS)gcc
PPU_AS     := $(CROSS)as
PPU_AR     := $(CROSS)ar

PS3DEV     ?= $(error PS3DEV is not set - run: source scripts/env.sh)
PS3DK      ?= $(PS3DEV)/ps3dk

first_of    = $(firstword $(wildcard $(1) $(addsuffix .exe,$(1))) $(2))
SPU_CC     := $(call first_of,$(PS3DEV)/spu/bin/spu-elf-gcc,spu-elf-gcc)
SPU_AR     := $(call first_of,$(PS3DEV)/spu/bin/spu-elf-ar,spu-elf-ar)
BIN2S      := $(call first_of,$(PS3DEV)/bin/bin2s $(PS3DK)/bin/bin2s,$(PS3DEV)/bin/bin2s)
TASK_LD    := $(firstword $(wildcard ../libspurs_task/scripts/spurs_task.ld) \
                          $(PS3DK)/spu/ldscripts/spurs_task.ld)
# The archives that the tasks are linked with: of this tree, or installed.
built_or_installed = $(firstword $(wildcard ../$(1)/build/$(1).a) $(PS3DK)/spu/lib/$(1).a)
TASK_LIBS  := $(call built_or_installed,libspurs_task) $(call built_or_installed,libsync)

WARN       := -O2 -Wall -Wextra -std=gnu11 -DNDEBUG -ffunction-sections -fdata-sections -MMD -MP
PPU_CFLAGS := $(WARN) -mcpu=cell -I../include -I$(PS3DK)/ppu/include
# ../include last: it also holds PPU headers of the same names.
SPU_CFLAGS := $(WARN) -I../include-spu -I$(PS3DK)/spu/include -idirafter ../include

B          := build
KINDS      := inflate deflate
PPU_SRC    := $(KINDS:%=ppu_%_queue)
SPU_SRC    := inflate_raw deflate_raw spu_inflate spu_deflate spu_fetch_inflate \
              spu_fetch_deflate spu_dma_put $(KINDS:%=spu_%_queue)
TASK_OBJ   := $(KINDS:%=$(B)/ps3dk_edgezlib_%_task.o)
LIBS       := $(B)/ppu/libedgezlib.a $(B)/lp64/libedgezlib.a $(B)/spu/libedgezlib.a $(B)/pic/libedgezlib.a

.PHONY: all install clean
all: $(LIBS)

$(B)/ppu/libedgezlib.a: $(PPU_SRC:%=$(B)/ppu/%.o) $(TASK_OBJ)
$(B)/lp64/libedgezlib.a: $(PPU_SRC:%=$(B)/lp64/%.o) $(TASK_OBJ)
$(B)/ppu/libedgezlib.a $(B)/lp64/libedgezlib.a:
	@rm -f $@
	$(PPU_AR) rcs $@ $^

$(B)/spu/libedgezlib.a: $(SPU_SRC:%=$(B)/spu/%.o)
$(B)/pic/libedgezlib.a: $(SPU_SRC:%=$(B)/pic/%.o)
$(B)/spu/libedgezlib.a $(B)/pic/libedgezlib.a:
	@rm -f $@
	$(SPU_AR) rcs $@ $^

$(B)/ppu/%.o: src/%.c
	@mkdir -p $(@D)
	$(PPU_CC) $(PPU_CFLAGS) -c -o $@ $<
$(B)/lp64/%.o: src/%.c
	@mkdir -p $(@D)
	$(PPU_CC) $(PPU_CFLAGS) -mlp64 -c -o $@ $<
$(B)/spu/%.o: src/%.c
	@mkdir -p $(@D)
	$(SPU_CC) $(SPU_CFLAGS) -c -o $@ $<
$(B)/pic/%.o: src/%.c
	@mkdir -p $(@D)
	$(SPU_CC) $(SPU_CFLAGS) -fpic -c -o $@ $<

# The task images.  Linked inside $(B) with a bare name, so that the name note
# carries no build directory.
$(B)/inflate_task.o: src/spu_task.c
	@mkdir -p $(@D)
	$(SPU_CC) $(SPU_CFLAGS) -c -o $@ $<
$(B)/deflate_task.o: src/spu_task.c
	@mkdir -p $(@D)
	$(SPU_CC) $(SPU_CFLAGS) -DEDGEZLIB_DEFLATE -c -o $@ $<
$(B)/ps3dk_edgezlib_%_task.elf: $(B)/%_task.o $(B)/spu/libedgezlib.a $(TASK_LD) $(TASK_LIBS)
	cd $(B) && $(SPU_CC) -nostartfiles -Wl,--gc-sections -Wl,-Map,$*_task.map \
		-T $(abspath $(TASK_LD)) -L$(abspath $(PS3DK)/spu/lib) \
		$*_task.o spu/libedgezlib.a $(abspath $(TASK_LIBS)) -o $(notdir $@)
$(B)/ps3dk_edgezlib_%_task.s: $(B)/ps3dk_edgezlib_%_task.elf
	$(BIN2S) -a 128 $< > $@
$(B)/ps3dk_edgezlib_%_task.o: $(B)/ps3dk_edgezlib_%_task.s
	$(PPU_AS) -o $@ $<

install: all
	@install -d $(PS3DK)/ppu/lib/lp64 $(PS3DK)/spu/lib/pic
	@install -m 0644 $(B)/ppu/libedgezlib.a $(PS3DK)/ppu/lib/libedgezlib.a
	@install -m 0644 $(B)/lp64/libedgezlib.a $(PS3DK)/ppu/lib/lp64/libedgezlib.a
	@install -m 0644 $(B)/spu/libedgezlib.a $(PS3DK)/spu/lib/libedgezlib.a
	@install -m 0644 $(B)/pic/libedgezlib.a $(PS3DK)/spu/lib/pic/libedgezlib.a
	@echo "installed libedgezlib.a (PPU ILP32 + LP64, SPU + pic)"

clean:
	rm -rf $(B)

.SECONDARY:

-include $(wildcard $(B)/*.d $(B)/*/*.d)
