# sdk/libdbg/Makefile -- PPU thread stack back traces (<cell/dbg.h>).
#
# Outputs, ILP32 and LP64:
#   libdbg.a -> $(PS3DK)/ppu/lib/ and $(PS3DK)/ppu/lib/lp64/
#
# -fno-optimize-sibling-calls: the entry points find the caller's frame
# through their own frame, so they must never turn into sibling calls.

CROSS      ?= powerpc64-ps3-elf-
PPU_CC     := $(CROSS)gcc
PPU_AR     := $(CROSS)ar
PPU_RANLIB := $(CROSS)ranlib

PS3DEV     ?= $(error PS3DEV is not set - run: source scripts/env.sh)
PS3DK      ?= $(PS3DEV)/ps3dk

PPU_CFLAGS := -O2 -Wall -Wextra -mcpu=cell -std=gnu99 -ffunction-sections -fdata-sections \
              -fno-optimize-sibling-calls -I../include -Isrc
DEPFLAGS   := -MMD -MP
ARFLAGS    := rcs

PPU_BUILD      := build
PPU_LP64_BUILD := build-lp64

PPU_INSTALL_LIB      := $(PS3DK)/ppu/lib
PPU_INSTALL_LIB_LP64 := $(PPU_INSTALL_LIB)/lp64

.PHONY: all install clean

all: $(PPU_BUILD)/libdbg.a $(PPU_LP64_BUILD)/libdbg.a

$(PPU_BUILD)/libdbg.a: $(PPU_BUILD)/dbg_stack.o
	$(PPU_AR) $(ARFLAGS) $@ $^
	$(PPU_RANLIB) $@

$(PPU_LP64_BUILD)/libdbg.a: $(PPU_LP64_BUILD)/dbg_stack.o
	$(PPU_AR) $(ARFLAGS) $@ $^
	$(PPU_RANLIB) $@

$(PPU_BUILD)/%.o: src/%.c | $(PPU_BUILD)
	$(PPU_CC) $(PPU_CFLAGS) $(DEPFLAGS) -c -o $@ $<

$(PPU_LP64_BUILD)/%.o: src/%.c | $(PPU_LP64_BUILD)
	$(PPU_CC) $(PPU_CFLAGS) -mlp64 $(DEPFLAGS) -c -o $@ $<

$(PPU_BUILD) $(PPU_LP64_BUILD):
	@mkdir -p $@

install: all
	@install -d $(PPU_INSTALL_LIB) $(PPU_INSTALL_LIB_LP64)
	@install -m 0644 $(PPU_BUILD)/libdbg.a $(PPU_INSTALL_LIB)/libdbg.a
	@install -m 0644 $(PPU_LP64_BUILD)/libdbg.a $(PPU_INSTALL_LIB_LP64)/libdbg.a
	@echo "installed libdbg (PPU ILP32 + LP64)"

clean:
	rm -rf $(PPU_BUILD) $(PPU_LP64_BUILD)

.SECONDARY:

-include $(wildcard $(PPU_BUILD)/*.d)
-include $(wildcard $(PPU_LP64_BUILD)/*.d)
