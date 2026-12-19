# sdk/libm_sysnames/Makefile
#
# Builds + installs the system C maths library's remaining export names as a
# PPU static archive, for both PPU data models (ILP32 + LP64).  The system
# libm's own export names (the f4fast vector forms and their underscore
# twins, the underscore accurate vector twins, and the underscore scalar fast
# forms) never existed in our tree: libm_stub.a is a linker script pulling in
# the toolchain newlib libm, so those names had no provider.  This archive
# supplies them, and scripts/build-cell-stub-archives.sh makes libm_stub.a's
# linker script pull it in after -lm.
#
# PPU only: the system libm is a PPU module (sys_libm); the SPU side has its
# own libsimdmath and needs no equivalent here.  Modelled on sdk/libsimdmath
# (same cross compilers, install prefix conventions, per-arch split).

PS3DEV     ?= $(error PS3DEV is not set - run: source scripts/env.sh)
PS3DK      ?= $(PS3DEV)/ps3dk
CROSS      ?= powerpc64-ps3-elf-
PPU_CC     := $(CROSS)gcc
PPU_AR     := $(CROSS)ar
PPU_RANLIB := $(CROSS)ranlib

PPU_LIB      := $(PS3DK)/ppu/lib
PPU_LIB_LP64 := $(PPU_LIB)/lp64
PPU_INC      := $(PS3DK)/ppu/include

PPU_BUILD      := build
PPU_BUILD_LP64 := build-lp64

COMMON_FLAGS := -O2 -Wall -Wextra -Werror -std=c11
# The SDK include directory must be named explicitly: build-sdk.sh sets
# PS3DK_NO_DEFAULT_INCLUDE=1 so that building the SDK never sees an installed
# SDK's headers through the compiler's default include spec.  <simdmath.h>
# includes <simdmath/_name.h>, which resolves from the -I paths, so both the
# include root and its simdmath/ subdir are passed (the same set the other SDK
# library Makefiles use).
INC_FLAGS      := -I$(PPU_INC) -I$(PPU_INC)/simdmath
PPU_CFLAGS      := $(COMMON_FLAGS) $(INC_FLAGS) -mcpu=cell
PPU_CFLAGS_LP64 := $(COMMON_FLAGS) $(INC_FLAGS) -mcpu=cell -mlp64

SRCS := f4fast.c f4_twins.c f_scalar.c f_scalar_nou.c
OBJS      := $(addprefix $(PPU_BUILD)/,$(SRCS:.c=.o))
OBJS_LP64 := $(addprefix $(PPU_BUILD_LP64)/,$(SRCS:.c=.o))
LIB_OUT      := $(PPU_BUILD)/libm_sysnames.a
LIB_OUT_LP64 := $(PPU_BUILD_LP64)/libm_sysnames.a

all: $(LIB_OUT) $(LIB_OUT_LP64)

$(PPU_BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	@echo "  CC    $<"
	@$(PPU_CC) $(PPU_CFLAGS) -c $< -o $@

$(PPU_BUILD_LP64)/%.o: %.c
	@mkdir -p $(dir $@)
	@echo "  CC    $< (lp64)"
	@$(PPU_CC) $(PPU_CFLAGS_LP64) -c $< -o $@

$(LIB_OUT): $(OBJS)
	@echo "  AR    $(LIB_OUT)"
	@$(PPU_AR) rcs $@ $^
	@$(PPU_RANLIB) $@

$(LIB_OUT_LP64): $(OBJS_LP64)
	@echo "  AR    $(LIB_OUT_LP64)"
	@$(PPU_AR) rcs $@ $^
	@$(PPU_RANLIB) $@

install: all
	@install -d $(PPU_LIB) $(PPU_LIB_LP64)
	@install -m 0644 $(LIB_OUT)      $(PPU_LIB)/libm_sysnames.a
	@install -m 0644 $(LIB_OUT_LP64) $(PPU_LIB_LP64)/libm_sysnames.a
	@echo "  libm_sysnames  PPU (ILP32+LP64) archives"

clean:
	@rm -rf $(PPU_BUILD) $(PPU_BUILD_LP64)

.PHONY: all install clean
