# sdk/libgcm_spu/Makefile -- GCM command generation on the SPU.
#
# Outputs:
#   libgcm_spu.a  -> $(SPU_PREFIX)/spu-elf/lib/ (canonical)
#                 -> $(PS3DK)/spu/lib/          (compatibility mirror)
#
# <cell/gcm_spu.h>: the cellGcmSet* writers (and the C++ cell::Gcm forms)
# run on the SPU and build command words in local store.  The header
# writers are inline; this library holds their out-of-line parts, built
# for the SPU from the same sources as the PPU libgcm_cmd.a:
#   - the legacy emitters (rsx_legacy: commands, fragment/vertex program
#     writers, rsx_internal), without buffer.c / init.c / mm.c (PPU only);
#   - the Cg program walkers and branch stripper, the swizzle converter,
#     the Cell-named link forms;
#   - cellGcmSetupContextData with its SPU contract (src/gcm_spu_setup.c).
#
# -fno-strict-aliasing: the parameter writers store floats into a local
# array that the inline-transfer writer reads back as words; inlined on the
# SPU at -O2 GCC flags the reads as possibly before the stores.  Turning the
# aliasing assumption off keeps the stores and loads in program order.

PS3DEV     ?= $(error PS3DEV is not set - run: source scripts/env.sh)
PS3DK      ?= $(PS3DEV)/ps3dk
SPU_PREFIX ?= $(PS3DEV)/spu

INSTALL_LIB := $(SPU_PREFIX)/spu-elf/lib
INSTALL_LIB_MIRROR := $(PS3DK)/spu/lib

override CC := spu-elf-gcc
AR := spu-elf-ar

CMD := ../libgcm_cmd
INC := -I../include-spu -I$(CMD)/include -I../include

CFLAGS := -O2 -Wall -Wextra -Werror -std=gnu11 -fno-strict-aliasing \
          -ffunction-sections -fdata-sections -Wno-unused-parameter $(INC)
LEGACY_CFLAGS := -O2 -Wall -Werror -std=gnu11 -fno-strict-aliasing \
          -ffunction-sections -fdata-sections -Wno-unused-parameter \
          -Wno-implicit-fallthrough $(INC) -I../include/rsx -DLIBRSX_INTERNAL

BUILD  := build
LEGACY := commands rsx_internal fragment_program vertex_program
SHARED := gcm_cg gcm_cg_strip convert_swizzle gcm_rsx_wrappers gcm_state_link
OWN    := gcm_spu_setup
OBJS   := $(addprefix $(BUILD)/,$(addsuffix .o,$(LEGACY) $(SHARED) $(OWN)))
LIB    := $(BUILD)/libgcm_spu.a

.PHONY: all install clean

all: $(LIB)

$(LIB): $(OBJS)
	@echo "  AR    $(notdir $@)"
	@$(AR) rcs $@ $(OBJS)

$(addprefix $(BUILD)/,$(addsuffix .o,$(LEGACY))): $(BUILD)/%.o: $(CMD)/src/rsx_legacy/%.c | $(BUILD)
	@echo "  CC    $(notdir $<) (spu)"
	@$(CC) $(LEGACY_CFLAGS) -c $< -o $@

$(addprefix $(BUILD)/,$(addsuffix .o,$(SHARED))): $(BUILD)/%.o: $(CMD)/src/%.c | $(BUILD)
	@echo "  CC    $(notdir $<) (spu)"
	@$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%.o: src/%.c | $(BUILD)
	@echo "  CC    $(notdir $<)"
	@$(CC) $(CFLAGS) -c $< -o $@

$(BUILD):
	@mkdir -p $@

install: $(LIB)
	@install -d $(INSTALL_LIB) $(INSTALL_LIB_MIRROR)
	@install -m 0644 $(LIB) $(INSTALL_LIB)/libgcm_spu.a
	@install -m 0644 $(LIB) $(INSTALL_LIB_MIRROR)/libgcm_spu.a
	@echo "  lib    libgcm_spu.a"

clean:
	@rm -rf $(BUILD)
