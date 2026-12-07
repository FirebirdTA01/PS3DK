# sdk/libhash/Makefile -- PPU and SPURS message-digest libraries (<cell/hash/*.h>).
#
# Outputs, ILP32 and LP64:
#   libmd5.a libsha1.a libsha224.a libsha256.a libsha384.a libsha512.a
#   libmd5SPURS.a libsha1SPURS.a libsha224SPURS.a libsha256SPURS.a libsha384SPURS.a libsha512SPURS.a
#     -> $(PS3DK)/ppu/lib/ and $(PS3DK)/ppu/lib/lp64/
#
# One archive per algorithm, as programs link them.  SHA-224 and SHA-384
# compile their own copy of the SHA-256 / SHA-512 compression function
# (sha256_core.h, sha512_core.h), so no archive needs another.
#
# SPURS archives embed an SPU Task2 ELF compiled from the same algorithm core
# (src/<alg>.c) linked against libspurs_task.a + spurs_task.ld, then wrapped
# via bin2s -a 128 -> powerpc64-ps3-elf-as (same pipeline as libdbgfont).

CROSS      ?= powerpc64-ps3-elf-
PPU_CC     := $(CROSS)gcc
PPU_AS     := $(CROSS)as
PPU_AR     := $(CROSS)ar
PPU_RANLIB := $(CROSS)ranlib

PS3DEV     ?= $(error PS3DEV is not set - run: source scripts/env.sh)
PS3DK      ?= $(PS3DEV)/ps3dk

SPU_CC     := $(firstword \
    $(wildcard $(PS3DEV)/spu/bin/spu-elf-gcc) \
    $(wildcard $(PS3DEV)/spu/bin/spu-elf-gcc.exe) \
    spu-elf-gcc)

BIN2S      := $(firstword \
    $(wildcard $(PS3DEV)/bin/bin2s) \
    $(wildcard $(PS3DEV)/bin/bin2s.exe) \
    $(wildcard $(PS3DK)/bin/bin2s) \
    $(wildcard $(PS3DK)/bin/bin2s.exe) \
    $(PS3DEV)/bin/bin2s)

SPURS_TASK_LD := $(firstword \
    $(wildcard ../libspurs_task/scripts/spurs_task.ld) \
    $(PS3DK)/spu/ldscripts/spurs_task.ld)

ALGOS       := md5 sha1 sha224 sha256 sha384 sha512
SPURS_ALGOS := md5 sha1 sha224 sha256 sha384 sha512

PPU_CFLAGS := -O2 -Wall -Wextra -mcpu=cell -std=gnu11 -ffunction-sections -fdata-sections \
              -I../include -I$(PS3DK)/ppu/include -Isrc
SPU_CFLAGS := -O2 -Wall -Wextra -std=gnu11 -ffreestanding -fno-exceptions \
              -ffunction-sections -fdata-sections \
              -I../libspurs_task/include -I../include -I../include-spu \
              -I$(PS3DK)/spu/include -Isrc
DEPFLAGS   := -MMD -MP
ARFLAGS    := rcs

PPU_BUILD      := build
PPU_LP64_BUILD := build-lp64
SPU_BUILD      := build-spu

PPU_ARCHIVES      := $(foreach a,$(ALGOS),$(PPU_BUILD)/lib$(a).a)
PPU_LP64_ARCHIVES := $(foreach a,$(ALGOS),$(PPU_LP64_BUILD)/lib$(a).a)

SPURS_ARCHIVES      := $(foreach a,$(SPURS_ALGOS),$(PPU_BUILD)/lib$(a)SPURS.a)
SPURS_LP64_ARCHIVES := $(foreach a,$(SPURS_ALGOS),$(PPU_LP64_BUILD)/lib$(a)SPURS.a)

PPU_INSTALL_LIB      := $(PS3DK)/ppu/lib
PPU_INSTALL_LIB_LP64 := $(PPU_INSTALL_LIB)/lp64

SPU_ALG_FLAG_md5    := -DPS3TC_HASH_ALG_MD5
SPU_ALG_FLAG_sha1   := -DPS3TC_HASH_ALG_SHA1
SPU_ALG_FLAG_sha224 := -DPS3TC_HASH_ALG_SHA224
SPU_ALG_FLAG_sha256 := -DPS3TC_HASH_ALG_SHA256
SPU_ALG_FLAG_sha384 := -DPS3TC_HASH_ALG_SHA384
SPU_ALG_FLAG_sha512 := -DPS3TC_HASH_ALG_SHA512

.PHONY: all install clean

all: $(PPU_ARCHIVES) $(PPU_LP64_ARCHIVES) $(SPURS_ARCHIVES) $(SPURS_LP64_ARCHIVES)

# ---- PPU archives (static pattern rules avoid any overlap with lib*SPURS.a) ----

$(PPU_ARCHIVES): $(PPU_BUILD)/lib%.a: $(PPU_BUILD)/%.o
	$(PPU_AR) $(ARFLAGS) $@ $^
	$(PPU_RANLIB) $@

$(PPU_LP64_ARCHIVES): $(PPU_LP64_BUILD)/lib%.a: $(PPU_LP64_BUILD)/%.o
	$(PPU_AR) $(ARFLAGS) $@ $^
	$(PPU_RANLIB) $@

$(PPU_BUILD)/%.o: src/%.c | $(PPU_BUILD)
	$(PPU_CC) $(PPU_CFLAGS) $(DEPFLAGS) -c -o $@ $<

$(PPU_LP64_BUILD)/%.o: src/%.c | $(PPU_LP64_BUILD)
	$(PPU_CC) $(PPU_CFLAGS) -mlp64 $(DEPFLAGS) -c -o $@ $<

# ---- SPURS SPU Task2 ELF -> bin2s -> PPU .o ----

$(SPU_BUILD)/%.o: src/%.c | $(SPU_BUILD)
	$(SPU_CC) $(SPU_CFLAGS) $(DEPFLAGS) -c -o $@ $<

$(SPU_BUILD)/spu_hash_task_%.o: src/spu_hash_task.c | $(SPU_BUILD)
	$(SPU_CC) $(SPU_CFLAGS) $(SPU_ALG_FLAG_$*) $(DEPFLAGS) -c -o $@ $<

# Link inside $(SPU_BUILD) with a bare -o filename so .note.spu_name carries
# no build directory path.
$(SPU_BUILD)/ps3tc_%_spu_task.elf: $(SPU_BUILD)/spu_hash_task_%.o $(SPU_BUILD)/%.o $(SPURS_TASK_LD)
	cd $(SPU_BUILD) && $(SPU_CC) -nostartfiles -Wl,--gc-sections \
		-T $(abspath $(SPURS_TASK_LD)) \
		-L$(abspath ../libspurs_task/build) -L$(abspath $(PS3DK)/spu/lib) \
		spu_hash_task_$*.o $*.o -lspurs_task -o $(notdir $@)

$(SPU_BUILD)/ps3tc_%_spu_task.elf.s: $(SPU_BUILD)/ps3tc_%_spu_task.elf
	$(BIN2S) -a 128 $< > $@

$(SPU_BUILD)/ps3tc_%_spu_task.elf.o: $(SPU_BUILD)/ps3tc_%_spu_task.elf.s
	$(PPU_AS) -o $@ $<

# ---- SPURS PPU archives (ILP32 + LP64) ----

$(SPURS_ARCHIVES): $(PPU_BUILD)/lib%SPURS.a: $(PPU_BUILD)/%_spurs.o $(SPU_BUILD)/ps3tc_%_spu_task.elf.o
	$(PPU_AR) $(ARFLAGS) $@ $^
	$(PPU_RANLIB) $@

$(SPURS_LP64_ARCHIVES): $(PPU_LP64_BUILD)/lib%SPURS.a: $(PPU_LP64_BUILD)/%_spurs.o $(SPU_BUILD)/ps3tc_%_spu_task.elf.o
	$(PPU_AR) $(ARFLAGS) $@ $^
	$(PPU_RANLIB) $@

$(PPU_BUILD) $(PPU_LP64_BUILD) $(SPU_BUILD):
	@mkdir -p $@

install: all
	@install -d $(PPU_INSTALL_LIB) $(PPU_INSTALL_LIB_LP64)
	@for a in $(ALGOS); do \
		install -m 0644 $(PPU_BUILD)/lib$$a.a $(PPU_INSTALL_LIB)/lib$$a.a || exit 1; \
		install -m 0644 $(PPU_LP64_BUILD)/lib$$a.a $(PPU_INSTALL_LIB_LP64)/lib$$a.a || exit 1; \
	done
	@for a in $(SPURS_ALGOS); do \
		install -m 0644 $(PPU_BUILD)/lib$${a}SPURS.a $(PPU_INSTALL_LIB)/lib$${a}SPURS.a || exit 1; \
		install -m 0644 $(PPU_LP64_BUILD)/lib$${a}SPURS.a $(PPU_INSTALL_LIB_LP64)/lib$${a}SPURS.a || exit 1; \
	done
	@echo "installed lib{md5,sha1,sha224,sha256,sha384,sha512}{,SPURS} (PPU ILP32 + LP64)"

clean:
	rm -rf $(PPU_BUILD) $(PPU_LP64_BUILD) $(SPU_BUILD)

.SECONDARY:

-include $(wildcard $(PPU_BUILD)/*.d)
-include $(wildcard $(PPU_LP64_BUILD)/*.d)
-include $(wildcard $(SPU_BUILD)/*.d)
