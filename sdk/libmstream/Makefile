# libmstream (MultiStream audio mixer), PPU, both data models.
#
# The shipped archive needs the SPU mixer adapters, which are not written yet:
# until then only the bring-up archive builds (`make dev`), which adds the
# PPU-only development backend (ms_ppu_dev.c, -DMS_PPU_DEV_BACKEND).  It is for
# bring-up and local testing and is never installed.

CROSS    ?= powerpc64-ps3-elf-
CC       := $(CROSS)gcc
AR       := $(CROSS)ar
RANLIB   := $(CROSS)ranlib
PS3DEV   ?= $(error PS3DEV is not set - run: source scripts/env.sh)
PS3DK    ?= $(PS3DEV)/ps3dk
CFLAGS   := -O2 -Wall -Wextra -Werror \
            -mcpu=cell -std=c11 \
            -I../include -I$(PS3DK)/ppu/include
DEPFLAGS := -MMD -MP
ARFLAGS  := rcs

CORE_SRCS := ms_core.c ms_mix.c ms_api.c ms_core_api.c
DEV_SRCS  := $(CORE_SRCS) ms_ppu_dev.c

DEV_OBJ_DIR      := build-dev
DEV_LP64_OBJ_DIR := build-dev-lp64
DEV_ARCHIVE      := $(DEV_OBJ_DIR)/libmstream_ppudev.a
DEV_LP64_ARCHIVE := $(DEV_LP64_OBJ_DIR)/libmstream_ppudev.a
DEV_OBJS         := $(patsubst %.c,$(DEV_OBJ_DIR)/%.o,$(DEV_SRCS))
DEV_LP64_OBJS    := $(patsubst %.c,$(DEV_LP64_OBJ_DIR)/%.o,$(DEV_SRCS))

.PHONY: all dev install clean
all:
	@echo "libmstream: the shipped archive needs the SPU mixer (not yet); 'make dev' builds the bring-up archive"

dev: $(DEV_ARCHIVE) $(DEV_LP64_ARCHIVE)

$(DEV_ARCHIVE): $(DEV_OBJS)
	$(AR) $(ARFLAGS) $@ $^
	$(RANLIB) $@
$(DEV_LP64_ARCHIVE): $(DEV_LP64_OBJS)
	$(AR) $(ARFLAGS) $@ $^
	$(RANLIB) $@

$(DEV_OBJ_DIR)/%.o: %.c | $(DEV_OBJ_DIR)
	$(CC) $(CFLAGS) -DMS_PPU_DEV_BACKEND $(DEPFLAGS) -c -o $@ $<
$(DEV_LP64_OBJ_DIR)/%.o: %.c | $(DEV_LP64_OBJ_DIR)
	$(CC) $(CFLAGS) -mlp64 -DMS_PPU_DEV_BACKEND $(DEPFLAGS) -c -o $@ $<

$(DEV_OBJ_DIR) $(DEV_LP64_OBJ_DIR):
	@mkdir -p $@

install:
	@echo "libmstream: nothing to install until the SPU mixer exists"

clean:
	rm -rf $(DEV_OBJ_DIR) $(DEV_LP64_OBJ_DIR)

-include $(DEV_OBJS:.o=.d) $(DEV_LP64_OBJS:.o=.d)
