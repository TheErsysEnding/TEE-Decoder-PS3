# TEE Media Player PS3 V0.0.1 - the Mac simulator mp_sim (leaf 1.5): the same sources as the console's build with
# src/plat/mac instead of src/plat/ps3, built with clang (-Wall -Wextra -Werror).
#
#   make -C player/mac -j8            $(BUILD)/mp_sim and the HEVC block's SPE workers beside it (default build/)
#   make -C player/mac sources        what goes in, one file a line
#   make -C player/mac clean
#   run: player/mac/build/mp_sim, set up by the environment (src/plat/mac/plat_mac.h: MP_SIM_SCRIPT, MP_SIM_VOLUMES ...)
#
# What goes in (wildcards, as player/ps3/Makefile):
#   - every .c of player/src/{core,render,demux,audio,playback,ui,app,plat/mac} and player/assets/gen, except files
#     named *_ps3.c (the console's; *_mac.c files of the portable folders are this build's only); -DMP_PLAT_MAC=1, every
#     source folder on the include path;
#   - TEE HEVC's building block with its Mac platform, as hevc/tools/check_module_mac.mjs runs it: every .c of
#     hevc/baustein/tee_hevc but its PSL1GHT platform (thp_plat_ps3.c) and the SPU programs' images
#     (thevc_spu_images.c), with -DTHEVC_IMAGES_NONE, plus hevc/mac/th_plat_mac.c (main memory a shared mapping, every
#     SPE a worker process). The workers th_worker_entropy / th_worker_pixel are the SPU programs built with the
#     stand-in SPU headers (hevc/mac/th_worker.c, hevc/mac/spu_stub); th_plat_mac.c finds them beside mp_sim (or in
#     $THP_WORKERS). Before that the build checks that the block's job formats are those of the programs' sources.
#     TEE VP9 has no Mac platform: on the Mac VP9 is the playback part's stand-in (mp_video.h);
#   - the third party (leaf 1.4): player/third_party/build/mac's flags.mk when there (TP_CFLAGS, TP_LIBS, TP_SRCS), else
#     every lib/*.a with include/, and the sources of every folder player/third_party/<name>/ but build/;
#   - zlib (the system's) and libpng (Homebrew, through pkg-config) when a source includes <png.h>: the software
#     renderer's PNG files. FreeType is not linked (only the asset tools use it);
#   - EXTRA_SRCS, EXTRA_CFLAGS, EXTRA_LIBS. For tests, PLAYER_SRCS, BLOCK_SRCS, TP_SRCS, TP_LIBS, TARGET and BUILD on
#     the command line replace their lists (player/tests/plat/hevc_mac.sh builds the platform with the HEVC block).
.SUFFIXES:
.DELETE_ON_ERROR:

CC       := clang
ROOT     := $(abspath $(CURDIR)/../..)
PLAYER   := $(ROOT)/player
BUILD    ?= build
OUT      := $(abspath $(CURDIR)/$(BUILD))
OBJ      := $(OUT)/obj
TARGET   ?= mp_sim
HEVCP    := $(ROOT)/hevc
HEVC     := $(HEVCP)/baustein/tee_hevc

# ---- the third party: libraries and sources (leaf 1.4) --------------------------------------------------------------
TP_MAC   := $(PLAYER)/third_party/build/mac
-include $(TP_MAC)/flags.mk
TP_SRC_DIRS := $(sort $(filter-out $(PLAYER)/third_party/build,$(patsubst %/,%,$(dir $(wildcard $(PLAYER)/third_party/*/*.c)))))
TP_SRCS  ?= $(sort $(foreach d,$(TP_SRC_DIRS),$(wildcard $(d)/*.c)))
TP_CFLAGS ?= $(foreach d,$(wildcard $(TP_MAC)/include) $(TP_SRC_DIRS),-I$(d))
TP_LIBS  ?= $(sort $(wildcard $(TP_MAC)/lib/*.a $(TP_MAC)/*.a))

# ---- the sources ------------------------------------------------------------------------------------------------------
SRC_DIRS := core render demux audio playback library image ui app plat/mac
PLAYER_SRCS := $(filter-out %_ps3.c,$(foreach d,$(SRC_DIRS),$(wildcard $(PLAYER)/src/$(d)/*.c))) \
               $(wildcard $(PLAYER)/assets/gen/*.c)
BLOCK_SRCS := $(filter-out $(HEVC)/thp_plat_ps3.c $(HEVC)/thevc_spu_images.c,$(sort $(wildcard $(HEVC)/*.c))) \
              $(HEVCP)/mac/th_plat_mac.c
ALL_SRCS := $(PLAYER_SRCS) $(BLOCK_SRCS) $(TP_SRCS) $(abspath $(EXTRA_SRCS))
IN_SRCS  := $(filter $(ROOT)/%,$(ALL_SRCS))
EX_SRCS  := $(filter-out $(ROOT)/%,$(ALL_SRCS))
IN_OBJS  := $(patsubst $(ROOT)/%.c,$(OBJ)/%.o,$(IN_SRCS))
EX_OBJS  := $(foreach s,$(EX_SRCS),$(OBJ)/extra/$(notdir $(s:.c=.o)))
OFILES   := $(IN_OBJS) $(EX_OBJS)

# libpng only when a source wants it
PNG_USERS := $(shell grep -l '<png.h>' $(PLAYER_SRCS) /dev/null 2>/dev/null)
ifneq ($(strip $(PNG_USERS)),)
PNG_CFLAGS := $(shell pkg-config --cflags libpng 2>/dev/null)
PNG_LIBS   := $(or $(shell pkg-config --libs libpng 2>/dev/null),-L/opt/homebrew/lib -lpng)
endif

# ---- flags ------------------------------------------------------------------------------------------------------------
INCLUDES := $(foreach d,$(SRC_DIRS),-I$(PLAYER)/src/$(d)) -I$(PLAYER)/assets/gen -I$(HEVC) $(TP_CFLAGS) $(PNG_CFLAGS)
CFLAGS   := -std=gnu99 -O2 -g -ffp-contract=off -Wall -Wextra -Werror -DMP_PLAT_MAC=1 -DTHEVC_IMAGES_NONE $(INCLUDES) $(EXTRA_CFLAGS)
LIBS     := $(TP_LIBS) $(PNG_LIBS) $(EXTRA_LIBS) -lz -lm -lpthread

# ---- the HEVC block's SPE workers (as hevc/tools/check_module_mac.mjs builds them) ------------------------------------
STUB     := $(HEVCP)/mac/spu_stub
WFLAGS   := -std=gnu99 -O2 -g -Wall -Wextra -Werror
SAN      := -fsanitize=alignment -fno-sanitize-recover=alignment
WINC     := -I$(HEVCP)/common -I$(HEVCP)/ps3/source -I$(HEVCP)/mac
WORKERS  := $(OUT)/th_worker_entropy $(OUT)/th_worker_pixel
JOB_HEADERS := hevc_ejob.h hevc_pjob.h hevc_rec.h hevc_px.h

.PHONY: all sources clean jobcheck
all: $(OUT)/$(TARGET) $(WORKERS)

sources:
	@for f in $(sort $(ALL_SRCS)) $(TP_LIBS); do echo "$${f#$(ROOT)/}"; done

$(IN_OBJS): $(OBJ)/%.o: $(ROOT)/%.c
	@mkdir -p $(dir $@)
	@echo "$*.c"
	@$(CC) -MMD -MP $(CFLAGS) -c $< -o $@

define extra_rule
$(OBJ)/extra/$(notdir $(1:.c=.o)): $(1)
	@mkdir -p $$(dir $$@)
	@echo "$(1)"
	@$$(CC) -MMD -MP $$(CFLAGS) -c $$< -o $$@
endef
$(foreach s,$(EX_SRCS),$(eval $(call extra_rule,$(s))))

$(OUT)/$(TARGET): $(OFILES)
	@echo "linking $(notdir $@) ($(words $(OFILES)) objects)"
	@$(CC) $(OFILES) $(LIBS) -o $@

# the workers run the programs of hevc/ps3 (the sources the block's SPU images were made from): their job formats
# must be the block's
$(OUT)/.jobcheck: $(addprefix $(HEVC)/,$(JOB_HEADERS)) $(addprefix $(HEVCP)/common/,$(JOB_HEADERS))
	@mkdir -p $(OUT)
	@for h in $(JOB_HEADERS); do \
	  sed '1,2{/building block - made by/d;/project.s file and run the script again/d;}' $(HEVC)/$$h | cmp -s - $(HEVCP)/common/$$h || \
	  { echo "$$h of hevc/baustein/tee_hevc differs from hevc/common's: the Mac workers would not match the block"; exit 1; }; \
	done
	@touch $@

$(OBJ)/workers/spe_program.o: $(STUB)/spe_program.c $(OUT)/.jobcheck
	@mkdir -p $(dir $@)
	@echo "hevc/mac/spu_stub/spe_program.c (the entropy program)"
	@$(CC) $(WFLAGS) -Wno-unused-parameter -I$(STUB) -I$(HEVCP)/ps3/spu_entropy -I$(HEVCP)/ps3/source -I$(HEVCP)/common -c $< -o $@

$(OBJ)/workers/px_program.o: $(STUB)/px_program.c $(OUT)/.jobcheck
	@mkdir -p $(dir $@)
	@echo "hevc/mac/spu_stub/px_program.c (the pixel program)"
	@$(CC) $(WFLAGS) $(SAN) -Wno-unused-parameter -I$(STUB)/simd -I$(STUB) -I$(HEVCP)/ps3/spu_pixel/source -I$(HEVCP)/ps3/source \
	  -I$(HEVCP)/common -c $< -o $@

$(OUT)/th_worker_entropy: $(HEVCP)/mac/th_worker.c $(OBJ)/workers/spe_program.o
	@echo "linking $(notdir $@)"
	@$(CC) $(WFLAGS) -DTHW_ENTROPY $(WINC) -o $@ $^

$(OUT)/th_worker_pixel: $(HEVCP)/mac/th_worker.c $(OBJ)/workers/px_program.o
	@echo "linking $(notdir $@)"
	@$(CC) $(WFLAGS) $(SAN) -DTHW_PIXEL $(WINC) -o $@ $^ $(addprefix $(HEVCP)/common/,hevc_inter.c hevc_intra.c hevc_tr.c hevc_avail.c)

clean:
	@echo clean ...
	@rm -rf $(OUT)

-include $(IN_OBJS:.o=.d) $(EX_OBJS:.o=.d)
