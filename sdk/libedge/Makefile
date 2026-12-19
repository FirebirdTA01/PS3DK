# sdk/libedge/Makefile -- compression and texture blocks on the SPUs:
#   libedgezlib  raw deflate data           <edge/zlib/edgezlib_{ppu,spu}.h>
#   libedgelzma  LZMA, decompression only   <edge/lzma/edgelzma_{ppu,spu}.h>
#   libedgelzo   LZO1X                      <edge/lzo/edgelzo_{ppu,spu}.h>
#   libedgedxt   DXT1, DXT3, DXT5           <edge/dxt/edgedxt.h>, SPU only
#   libedgegeom  vertexes and triangles     <edge/geom/edgegeom.h>, SPU only
#   libedgeanim  poses of skeletons         <edge/anim/edgeanim_{spu,ppu}.h>
#   libedgepost  filters over pictures      <edge/post/edgepost_{spu,framework_spu,ppu}.h>
#   libedgegeomtool  models for libedgegeom <edge/libedgegeomtool/libedgegeomtool{,_wrap}.h>,
#   libedgeanimtool  files for libedgeanim  <edge/libedgeanimtool/libedgeanimtool_*.h>,
#                both for the PPU, and as sources for tools on any computer
#
# Of the first three: the PPU archive (ILP32 and LP64) has the queues and tasks and carries
# the SPURS task images; the SPU archive (also -fpic) has the same work for SPU
# programs, and adding to the queues from there.  Queues, tasks and transfers
# are one set of sources, compiled for each library (src/family.h).

CROSS      ?= powerpc64-ps3-elf-
PPU_CC     := $(CROSS)gcc
PPU_AS     := $(CROSS)as
PPU_AR     := $(CROSS)ar

PS3DEV     ?= $(error PS3DEV is not set - run: source scripts/env.sh)
PS3DK      ?= $(PS3DEV)/ps3dk

first_of    = $(firstword $(wildcard $(1) $(addsuffix .exe,$(1))) $(2))
SPU_CC     := $(call first_of,$(PS3DEV)/spu/bin/spu-elf-gcc,spu-elf-gcc)
SPU_CXX    := $(call first_of,$(PS3DEV)/spu/bin/spu-elf-g++,spu-elf-g++)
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
FAMILIES   := zlib lzma lzo
SPU_ONLY   := dxt geom anim post
PPU_ONLY   := anim post
TOOLS      := geomtool animtool

DEFINE_zlib := -DEDGE_ZLIB
KINDS_zlib  := inflate deflate
CODEC_zlib  := zlib_inflate zlib_deflate spu_fetch_inflate spu_fetch_deflate
DEFINE_lzma := -DEDGE_LZMA
KINDS_lzma  := inflate
CODEC_lzma  := lzma_decode
DEFINE_lzo  := -DEDGE_LZO1X
KINDS_lzo   := inflate deflate
CODEC_lzo   := lzo1x_decode lzo1x_encode spu_fetch_deflate

LIBS       := $(foreach s,ppu lp64 spu pic,$(FAMILIES:%=$(B)/$(s)/libedge%.a)) \
              $(foreach s,spu pic,$(SPU_ONLY:%=$(B)/$(s)/libedge%.a)) \
              $(foreach s,ppu lp64,$(PPU_ONLY:%=$(B)/$(s)/libedge%.a) $(TOOLS:%=$(B)/$(s)/libedge%.a))

.PHONY: all install clean
all: $(LIBS)

# family(zlib|lzma|lzo): objects, archives and task images of one library.  An
# archive is made under another name first, so that it has no old members.
define family
PPU_OBJ_$(1)  := $(KINDS_$(1):%=ppu_%_queue)
SPU_OBJ_$(1)  := $(CODEC_$(1)) spu_dma_put $(KINDS_$(1):%=spu_%) $(KINDS_$(1):%=spu_%_queue)
TASK_OBJ_$(1) := $(KINDS_$(1):%=$(B)/$(1)/ps3dk_edge$(1)_%_task.o)

$(B)/ppu/libedge$(1).a: $$(PPU_OBJ_$(1):%=$(B)/$(1)/ppu/%.o) $$(TASK_OBJ_$(1))
$(B)/lp64/libedge$(1).a: $$(PPU_OBJ_$(1):%=$(B)/$(1)/lp64/%.o) $$(TASK_OBJ_$(1))
$(B)/ppu/libedge$(1).a $(B)/lp64/libedge$(1).a:
	@mkdir -p $$(@D)
	$(PPU_AR) rcs $$@.new $$^
	@mv -f $$@.new $$@
$(B)/spu/libedge$(1).a: $$(SPU_OBJ_$(1):%=$(B)/$(1)/spu/%.o)
$(B)/pic/libedge$(1).a: $$(SPU_OBJ_$(1):%=$(B)/$(1)/pic/%.o)
$(B)/spu/libedge$(1).a $(B)/pic/libedge$(1).a:
	@mkdir -p $$(@D)
	$(SPU_AR) rcs $$@.new $$^
	@mv -f $$@.new $$@

$(B)/$(1)/ppu/%.o: src/%.c
	@mkdir -p $$(@D)
	$(PPU_CC) $(PPU_CFLAGS) $(DEFINE_$(1)) -c -o $$@ $$<
$(B)/$(1)/lp64/%.o: src/%.c
	@mkdir -p $$(@D)
	$(PPU_CC) $(PPU_CFLAGS) $(DEFINE_$(1)) -mlp64 -c -o $$@ $$<
$(B)/$(1)/spu/%.o: src/%.c
	@mkdir -p $$(@D)
	$(SPU_CC) $(SPU_CFLAGS) $(DEFINE_$(1)) -c -o $$@ $$<
$(B)/$(1)/pic/%.o: src/%.c
	@mkdir -p $$(@D)
	$(SPU_CC) $(SPU_CFLAGS) $(DEFINE_$(1)) -fpic -c -o $$@ $$<

# The task images.  Linked inside the build directory with a bare name, so that
# the name note carries no path.
$(B)/$(1)/inflate_task.o: src/spu_task.c
	@mkdir -p $$(@D)
	$(SPU_CC) $(SPU_CFLAGS) $(DEFINE_$(1)) -c -o $$@ $$<
$(B)/$(1)/deflate_task.o: src/spu_task.c
	@mkdir -p $$(@D)
	$(SPU_CC) $(SPU_CFLAGS) $(DEFINE_$(1)) -DEDGE_DEFLATE -c -o $$@ $$<
$(B)/$(1)/ps3dk_edge$(1)_%_task.elf: $(B)/$(1)/%_task.o $(B)/spu/libedge$(1).a $(TASK_LD) $(TASK_LIBS)
	cd $$(@D) && $(SPU_CC) -nostartfiles -Wl,--gc-sections -Wl,-Map,$$*_task.map \
		-T $(abspath $(TASK_LD)) -L$(abspath $(PS3DK)/spu/lib) \
		$$*_task.o $(abspath $(B))/spu/libedge$(1).a $(abspath $(TASK_LIBS)) -o $$(notdir $$@)
endef
$(foreach f,$(FAMILIES),$(eval $(call family,$(f))))

# The libraries without SPURS tasks, for the SPU.  -O3: their loops have no
# calls, and unrolled they need few branches.  The parts without loops over
# vertexes or joints are for size.
OBJ_dxt    := dxt_compress dxt_decompress
OBJ_anim   := anim_arrays anim_blend anim_evaluate anim_pose anim_space
OBJ_post   := mlaa_pass mlaa_rows post_blur post_convert post_framework post_resample post_rops post_tiles
OBJ_geom   := geom_formats geom_indexes geom_skin geom_cull geom_context geom_output
CXX_FLAGS  := $(filter-out -O2 -std=gnu11,$(SPU_CFLAGS)) -O3 -std=gnu++17 -fno-exceptions -fno-rtti

define spu_only
$(B)/spu/libedge$(1).a: $$(OBJ_$(1):%=$(B)/$(1)/spu/%.o)
$(B)/pic/libedge$(1).a: $$(OBJ_$(1):%=$(B)/$(1)/pic/%.o)
$(B)/spu/libedge$(1).a $(B)/pic/libedge$(1).a:
	@mkdir -p $$(@D)
	$(SPU_AR) rcs $$@.new $$^
	@mv -f $$@.new $$@
$(B)/$(1)/spu/%.o: src/%.cpp
	@mkdir -p $$(@D)
	$(SPU_CXX) $$(CXX_FLAGS) -c -o $$@ $$<
$(B)/$(1)/pic/%.o: src/%.cpp
	@mkdir -p $$(@D)
	$(SPU_CXX) $$(CXX_FLAGS) -fpic -c -o $$@ $$<
endef
$(foreach l,$(SPU_ONLY),$(eval $(call spu_only,$(l))))
$(foreach s,spu pic,$(B)/geom/$(s)/geom_context.o $(B)/geom/$(s)/geom_output.o $(B)/anim/$(s)/anim_pose.o $(B)/post/$(s)/post_framework.o): CXX_FLAGS += -Os

# And for the PPU, of src/ppu_<name>.cpp.
PPU_CXX       := $(CROSS)g++
PPU_CXX_FLAGS := $(filter-out -std=gnu11,$(PPU_CFLAGS)) -std=gnu++17 -fno-exceptions -fno-rtti

define ppu_only
$(B)/$(1)/ppu/%.o: src/%.cpp
	@mkdir -p $$(@D)
	$(PPU_CXX) $$(PPU_CXX_FLAGS) -c -o $$@ $$<
$(B)/$(1)/lp64/%.o: src/%.cpp
	@mkdir -p $$(@D)
	$(PPU_CXX) $$(PPU_CXX_FLAGS) -mlp64 -c -o $$@ $$<
$(B)/ppu/libedge$(1).a: $(B)/$(1)/ppu/ppu_$(1).o
$(B)/lp64/libedge$(1).a: $(B)/$(1)/lp64/ppu_$(1).o
$(B)/ppu/libedge$(1).a $(B)/lp64/libedge$(1).a:
	@mkdir -p $$(@D)
	$(PPU_AR) rcs $$@.new $$^
	@mv -f $$@.new $$@
endef
$(foreach l,$(PPU_ONLY),$(eval $(call ppu_only,$(l))))

# The libraries for tools.  Programs that have them use the C++ library anyway.
OBJ_geomtool  := geomtool_buffers geomtool_partition geomtool_scene
OBJ_animtool  := animtool_common animtool_packing animtool_skeleton animtool_animation

define tool
$(B)/ppu/libedge$(1).a: $$(OBJ_$(1):%=$(B)/$(1)/ppu/%.o)
$(B)/lp64/libedge$(1).a: $$(OBJ_$(1):%=$(B)/$(1)/lp64/%.o)
$(B)/ppu/libedge$(1).a $(B)/lp64/libedge$(1).a:
	@mkdir -p $$(@D)
	$(PPU_AR) rcs $$@.new $$^
	@mv -f $$@.new $$@
$(B)/$(1)/ppu/%.o: src/%.cpp
	@mkdir -p $$(@D)
	$(PPU_CXX) $$(PPU_CXX_FLAGS) -c -o $$@ $$<
$(B)/$(1)/lp64/%.o: src/%.cpp
	@mkdir -p $$(@D)
	$(PPU_CXX) $$(PPU_CXX_FLAGS) -mlp64 -c -o $$@ $$<
endef
$(foreach t,$(TOOLS),$(eval $(call tool,$(t))))
# The errors of this one are exceptions, which a tool can catch.
$(foreach s,ppu lp64,$(OBJ_animtool:%=$(B)/animtool/$(s)/%.o)): PPU_CXX_FLAGS += -fexceptions -frtti

# Their sources with all headers that they need, and a CMakeLists.txt.
SHARED_geomtool := edge_stdint edge_stdbool edge_version geom/edgegeom_attributes geom/edgegeom_structs \
                   libedgegeomtool/libedgegeomtool libedgegeomtool/libedgegeomtool_wrap
SHARED_animtool := edge_assert edge_printf edge_stdint edge_stdbool edge_version \
                   anim/edgeanim_common anim/edgeanim_macros anim/edgeanim_structs \
                   $(addprefix libedgeanimtool/libedgeanimtool_,animation argparser bitpacking bitstream \
                       common filewriter hashlist logging skeleton)

define install_tool
.PHONY: install-$(1)
install-$(1): all
	@install -d $(PS3DK)/ppu/lib/lp64 $(PS3DK)/share/edge$(1)/src
	@install -m 0644 $(B)/ppu/libedge$(1).a  $(PS3DK)/ppu/lib/
	@install -m 0644 $(B)/lp64/libedge$(1).a $(PS3DK)/ppu/lib/lp64/
	@install -m 0644 $(1)/CMakeLists.txt $(PS3DK)/share/edge$(1)/
	@install -m 0644 src/$(1).h $(OBJ_$(1):%=src/%.cpp) $(PS3DK)/share/edge$(1)/src/
	@for f in $(SHARED_$(1)); do \
		install -D -m 0644 ../include/edge/$$$$f.h $(PS3DK)/share/edge$(1)/include/edge/$$$$f.h || exit 1; \
	done
endef
$(foreach t,$(TOOLS),$(eval $(call install_tool,$(t))))

# The SPURS task of libedgepost.
$(B)/ppu/libedgepost.a: $(B)/post/ppu/ppu_mlaa.o $(B)/post/ps3dk_edgepost_mlaa_task.o
$(B)/lp64/libedgepost.a: $(B)/post/lp64/ppu_mlaa.o $(B)/post/ps3dk_edgepost_mlaa_task.o
$(B)/post/mlaa_task.o: $(B)/post/spu/mlaa_task.o
	cp $< $@
$(B)/post/ps3dk_edgepost_mlaa_task.elf: $(B)/post/mlaa_task.o $(B)/spu/libedgepost.a $(TASK_LD) $(TASK_LIBS)
	cd $(@D) && $(SPU_CC) -nostartfiles -Wl,--gc-sections -Wl,-Map,mlaa_task.map \
		-T $(abspath $(TASK_LD)) -L$(abspath $(PS3DK)/spu/lib) \
		mlaa_task.o $(abspath $(B))/spu/libedgepost.a $(abspath $(TASK_LIBS)) -o $(notdir $@)

%_task.s: %_task.elf
	$(BIN2S) -a 128 $< > $@
%_task.o: %_task.s
	$(PPU_AS) -o $@ $<

install: all $(TOOLS:%=install-%)
	@install -d $(PS3DK)/ppu/lib/lp64 $(PS3DK)/spu/lib/pic
	@for f in $(FAMILIES); do \
		install -m 0644 $(B)/ppu/libedge$$f.a  $(PS3DK)/ppu/lib/ && \
		install -m 0644 $(B)/lp64/libedge$$f.a $(PS3DK)/ppu/lib/lp64/ && \
		install -m 0644 $(B)/spu/libedge$$f.a  $(PS3DK)/spu/lib/ && \
		install -m 0644 $(B)/pic/libedge$$f.a  $(PS3DK)/spu/lib/pic/ || exit 1; \
	done
	@for f in $(SPU_ONLY); do \
		install -m 0644 $(B)/spu/libedge$$f.a $(PS3DK)/spu/lib/ && \
		install -m 0644 $(B)/pic/libedge$$f.a $(PS3DK)/spu/lib/pic/ || exit 1; \
	done
	@for f in $(PPU_ONLY); do \
		install -m 0644 $(B)/ppu/libedge$$f.a  $(PS3DK)/ppu/lib/ && \
		install -m 0644 $(B)/lp64/libedge$$f.a $(PS3DK)/ppu/lib/lp64/ || exit 1; \
	done
	@echo "installed libedge{dxt,geom}.a (SPU + pic), libedge{geom,anim}tool.a (PPU ILP32 + LP64, sources), libedge{anim,post}.a (PPU ILP32 + LP64, SPU + pic), libedge{zlib,lzma,lzo}.a (PPU ILP32 + LP64, SPU + pic)"

clean:
	rm -rf $(B)

.SECONDARY:

-include $(wildcard $(B)/*/*.d $(B)/*/*/*.d)
