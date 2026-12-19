# sdk/libpadfilter/Makefile -- PPU pad sensor low-pass filter (<cell/padfilter.h>).

CROSS      ?= powerpc64-ps3-elf-
PPU_CC     := $(CROSS)gcc
PPU_AR     := $(CROSS)ar
PPU_RANLIB := $(CROSS)ranlib

PS3DEV     ?= $(error PS3DEV is not set - run: source scripts/env.sh)
PS3DK      ?= $(PS3DEV)/ps3dk

SRC        := padfilter.c

PPU_CFLAGS := -O2 -Wall -Wextra -mcpu=cell -std=c11 -I../include -I$(PS3DK)/ppu/include
DEPFLAGS   := -MMD -MP
ARFLAGS    := rcs

PPU_BUILD      := build
PPU_LP64_BUILD := build-lp64

PPU_ARCHIVE      := $(PPU_BUILD)/libpadfilter.a
PPU_LP64_ARCHIVE := $(PPU_LP64_BUILD)/libpadfilter.a

PPU_INSTALL_LIB      := $(PS3DK)/ppu/lib
PPU_INSTALL_LIB_LP64 := $(PPU_INSTALL_LIB)/lp64

.PHONY: all install clean

all: $(PPU_ARCHIVE) $(PPU_LP64_ARCHIVE)

$(PPU_ARCHIVE): $(PPU_BUILD)/padfilter.o
	$(PPU_AR) $(ARFLAGS) $@ $^
	$(PPU_RANLIB) $@

$(PPU_LP64_ARCHIVE): $(PPU_LP64_BUILD)/padfilter.o
	$(PPU_AR) $(ARFLAGS) $@ $^
	$(PPU_RANLIB) $@

$(PPU_BUILD)/%.o: %.c | $(PPU_BUILD)
	$(PPU_CC) $(PPU_CFLAGS) $(DEPFLAGS) -c -o $@ $<

$(PPU_LP64_BUILD)/%.o: %.c | $(PPU_LP64_BUILD)
	$(PPU_CC) $(PPU_CFLAGS) -mlp64 $(DEPFLAGS) -c -o $@ $<

$(PPU_BUILD) $(PPU_LP64_BUILD):
	@mkdir -p $@

install: all
	@install -d $(PPU_INSTALL_LIB) $(PPU_INSTALL_LIB_LP64)
	install -m 0644 $(PPU_ARCHIVE) $(PPU_INSTALL_LIB)/libpadfilter.a
	install -m 0644 $(PPU_LP64_ARCHIVE) $(PPU_INSTALL_LIB_LP64)/libpadfilter.a
	@echo "installed libpadfilter.a (PPU ILP32 + LP64)"

clean:
	rm -rf $(PPU_BUILD) $(PPU_LP64_BUILD)

-include $(wildcard $(PPU_BUILD)/*.d)
-include $(wildcard $(PPU_LP64_BUILD)/*.d)
