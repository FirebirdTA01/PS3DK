# sdk/libdma/Makefile -- SPU-side MFC DMA helper library.
#
# Outputs:
#   libdma.a     -> $(SPU_PREFIX)/spu-elf/lib/ (canonical)
#                -> $(PS3DK)/spu/lib/           (compatibility mirror)
#
# The three extern entry points behind <cell/dma.h>: cellDmaAndWait (also
# used by the cellDmaGetUintN/PutUintN scalars), cellDmaLargeCmd (the
# cellDmaLarge* macros) and cellDmaUnalignedCmd (the cellDmaUnaligned* macros).
#
# Built with spu-elf-gcc.

PS3DEV     ?= $(error PS3DEV is not set - run: source scripts/env.sh)
PS3DK      ?= $(PS3DEV)/ps3dk
SPU_PREFIX ?= $(PS3DEV)/spu

INSTALL_LIB := $(SPU_PREFIX)/spu-elf/lib
INSTALL_LIB_MIRROR := $(PS3DK)/spu/lib

override CC := spu-elf-gcc
AR := spu-elf-ar

CFLAGS := -O2 -Wall -Wextra -fno-exceptions -ffreestanding \
          -I$(PS3DK)/spu/include

BUILD := build
OBJS  := $(BUILD)/dma_and_wait.o $(BUILD)/dma_large_cmd.o $(BUILD)/dma_unaligned_cmd.o
LIB   := $(BUILD)/libdma.a
# The same archive for position-independent programs (spu/lib/pic).
PIC_OBJS := $(OBJS:.o=.pic.o)
PIC_LIB  := $(BUILD)/pic/libdma.a

.PHONY: all install clean

all: $(LIB) $(PIC_LIB)

$(LIB): $(OBJS)
	@echo "  AR    $(notdir $@)"
	@$(AR) rcs $@ $(OBJS)

$(PIC_LIB): $(PIC_OBJS)
	@mkdir -p $(dir $@)
	@echo "  AR    pic/$(notdir $@)"
	@$(AR) rcs $@ $(PIC_OBJS)

$(BUILD)/%.pic.o: src/%.c | $(BUILD)
	@echo "  CC    $(notdir $<) (pic)"
	@$(CC) $(CFLAGS) -fpic -c $< -o $@

$(BUILD)/%.o: src/%.c | $(BUILD)
	@echo "  CC    $(notdir $<)"
	@$(CC) $(CFLAGS) -c $< -o $@

$(BUILD):
	@mkdir -p $@

install: $(LIB) $(PIC_LIB)
	@install -d $(INSTALL_LIB) $(INSTALL_LIB_MIRROR) $(INSTALL_LIB_MIRROR)/pic
	@install -m 0644 $(PIC_LIB) $(INSTALL_LIB_MIRROR)/pic/libdma.a
	@install -m 0644 $(LIB) $(INSTALL_LIB)/libdma.a
	@install -m 0644 $(LIB) $(INSTALL_LIB_MIRROR)/libdma.a
	@echo "  lib    libdma.a"

clean:
	@rm -rf $(BUILD)
