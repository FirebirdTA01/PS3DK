# Daisy's SPU implementation is in the headers. Supply the archive for -ldaisy.
PS3DEV     ?= $(error PS3DEV is not set)
PS3DK      ?= $(PS3DEV)/ps3dk
SPU_PREFIX ?= $(PS3DEV)/spu
AR         := spu-elf-ar

.PHONY: all install clean
all: build/libdaisy.a

build/libdaisy.a: Makefile
	mkdir -p build
	$(AR) rcs $@

install: all
	install -d "$(SPU_PREFIX)/spu-elf/lib" "$(PS3DK)/spu/lib"
	install -m 0644 build/libdaisy.a "$(SPU_PREFIX)/spu-elf/lib/"
	install -m 0644 build/libdaisy.a "$(PS3DK)/spu/lib/"

clean:
	rm -f build/libdaisy.a
