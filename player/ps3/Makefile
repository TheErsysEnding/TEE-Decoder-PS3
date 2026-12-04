#---------------------------------------------------------------------------------------------------------------------
# TEE Media Player PS3 - the PSL1GHT build (leaf 1.5, V0.0.2 since 3 Dec 2026). Toolchain: ~/ps3dev (ppu-gcc 13, the one TEE's apps run
# with on the console; the older GCC 7.2 toolchain of Desktop/CLAUDE-CODE/PS3/ps3dev froze the console once when
# mixed up - this Makefile takes ~/ps3dev's tools by their full paths and refuses another ppu-gcc).
#
#   make -C player/ps3 -j8            the ELF, the .self files, EBOOT.BIN and the packages (target "pkg", the default)
#   make -C player/ps3 sources        what goes in, one file a line
#   make -C player/ps3 elf / self     only the ELF / also the .self files (RPCS3 boots the .self)
#   make -C player/ps3 clean
#
# What goes in, without editing this file (wildcards - the other parts fill their folders):
#   - every .c of player/src/{core,render,demux,audio,playback,ui,app,plat/ps3} and player/assets/gen, except files
#     named *_mac.c (the simulator's; *_ps3.c files of the portable folders are this build's only). Every file is
#     compiled with -DMP_PLAT_PS3=1 and every source folder on the include path;
#   - TEE VP9's building block as its README says for PSL1GHT without the RSX part: tee_vp9.c, tv9_plat_ps3.c,
#     tv9_spu_images.c (vp9/baustein/tee_vp9, unchanged; not tv9_plat_cell.c - Sony's SDK - and not the -DTV9_RSX
#     files); TEE HEVC's: every .c of hevc/baustein/tee_hevc (thp_plat_ps3.c is its PSL1GHT platform);
#   - the RSX programs: player/ps3/shaders/*.fpasm (fragment) and *.vpasm (vertex), assembled by cgcomp -a into
#     $(BUILD)/shaders/<name>.fpo / .vpo and linked as data: const u8 <name>_fpo[] (_end, _size) declared in
#     <name>_fpo.h (include <ppu-types.h> before it), as PSL1GHT's bin2o does - $(BUILD)/shaders is on the include path;
#   - the third party (leaf 1.4): the PPU libraries of player/third_party/build/ppu - its flags.mk when there (TP_CFLAGS,
#     TP_LIBS, TP_SRCS), else every lib/*.a (and *.a) with include/ on the include path - and the sources of every
#     folder player/third_party/<name>/ but build/ (e.g. tee_opus/: TEE's Opus block), each folder on the include
#     path;
#   - EXTRA_SRCS (more .c files, e.g. the test's stubs: player/tests/plat/ps3_build.sh), EXTRA_CFLAGS, EXTRA_LIBS.
# Every warning is an error (-Wall -Werror). For tests, PLAYER_SRCS, BLOCK_SRCS, TP_SRCS, TP_LIBS, FPASM, VPASM, TARGET
# and BUILD given on the command line replace their lists (player/tests/plat/rpcs3_plat.sh builds the platform alone).
#
# Products, in $(BUILD) (default player/ps3/build, ignored by git): tee-media-player.elf (with its .map), .self and
# .fake.self, pkg/USRDIR/EBOOT.BIN (an NPDRM SELF, content id UP0001-TEEM00001_00-0000000000000000, as the test apps),
# pkg/PARAM.SFO (pkg/sfo.xml with the title "TEE Media Player PS3 V<MP_APP_VERSION>", TEEM00001, APP_VER 00.02, category HG), pkg/ICON0.PNG and
# pkg/PIC1.PNG (player/assets/gen's when there, else the placeholders in player/ps3/pkg), pkg/USRDIR/OFL.txt (the SIL
# Open Font License of the fonts compiled in, player/assets/fonts/OFL.txt: it goes with every copy), and the packages
# tee-media-player.pkg (PSL1GHT's pkg) and tee-media-player.gnpdrm.pkg (package_finalize) - the two kinds the test apps
# install on CFW and HEN. tools/console/ps3_cycle.sh deploys $(BUILD)/pkg/USRDIR/EBOOT.BIN.
#---------------------------------------------------------------------------------------------------------------------
.SUFFIXES:
.DELETE_ON_ERROR:

PS3DEV   := $(HOME)/ps3dev
PSL1GHT  := $(PS3DEV)
export PS3DEV PSL1GHT
include $(PSL1GHT)/ppu_rules

ROOT     := $(abspath $(CURDIR)/../..)
PLAYER   := $(ROOT)/player
BUILD    ?= build
OUT      := $(abspath $(CURDIR)/$(BUILD))
OBJ      := $(OUT)/obj
SHD      := $(OUT)/shaders
TARGET   := tee-media-player

# the version: mp_plat.h's MP_APP_VERSION (the one place it is written); PARAM.SFO's APP_VER is pkg/sfo.xml's
VERSION  := $(shell sed -n 's/^\#define MP_APP_VERSION "\([0-9][0-9.]*\)".*/\1/p' $(abspath $(CURDIR)/../src/core/mp_plat.h))
ifeq ($(VERSION),)
$(error no MP_APP_VERSION in player/src/core/mp_plat.h)
endif
TITLE    := TEE Media Player PS3 V$(VERSION)
APPID    := TEEM00001
CONTENTID:= UP0001-$(APPID)_00-0000000000000000
SFOXML   := $(CURDIR)/pkg/sfo.xml
ICON0    := $(firstword $(wildcard $(PLAYER)/assets/gen/ICON0.PNG) $(CURDIR)/pkg/ICON0.PNG)
PIC1     := $(firstword $(wildcard $(PLAYER)/assets/gen/PIC1.PNG) $(CURDIR)/pkg/PIC1.PNG)
# the fonts' licence travels with them (SIL OFL 1.1): USRDIR/OFL.txt
OFL      := $(PLAYER)/assets/fonts/OFL.txt

# ~/ps3dev's tools only, by their full paths
BIN      := $(PS3DEV)/bin
PPUBIN   := $(PS3DEV)/ppu/bin
CC       := $(PPUBIN)/ppu-gcc
AS       := $(PPUBIN)/ppu-as
STRIP    := $(PPUBIN)/ppu-strip
PPU_VERSION := $(shell $(CC) -dumpversion 2>/dev/null)
ifeq ($(filter 13.%,$(PPU_VERSION)),)
$(error $(CC) is not GCC 13 (it says "$(PPU_VERSION)") - the player is built with ~/ps3dev's toolchain only)
endif
ifneq ($(words $(CURDIR)),1)
$(error the path must not contain spaces (PSL1GHT's tools): $(CURDIR))
endif

# ---- the third party: PPU libraries and sources (leaf 1.4) ---------------------------------------------------------
TP_PPU   := $(PLAYER)/third_party/build/ppu
-include $(TP_PPU)/flags.mk
TP_SRC_DIRS := $(sort $(filter-out $(PLAYER)/third_party/build,$(patsubst %/,%,$(dir $(wildcard $(PLAYER)/third_party/*/*.c)))))
TP_SRCS  ?= $(sort $(foreach d,$(TP_SRC_DIRS),$(wildcard $(d)/*.c)))
TP_CFLAGS ?= $(foreach d,$(wildcard $(TP_PPU)/include) $(TP_SRC_DIRS),-I$(d))
TP_LIBS  ?= $(sort $(wildcard $(TP_PPU)/lib/*.a $(TP_PPU)/*.a))

# ---- the sources -----------------------------------------------------------------------------------------------------
SRC_DIRS := core render demux audio playback library image ui app plat/ps3
PLAYER_SRCS := $(filter-out %_mac.c,$(foreach d,$(SRC_DIRS),$(wildcard $(PLAYER)/src/$(d)/*.c))) \
               $(wildcard $(PLAYER)/assets/gen/*.c)
VP9      := $(ROOT)/vp9/baustein/tee_vp9
HEVC     := $(ROOT)/hevc/baustein/tee_hevc
BLOCK_SRCS := $(VP9)/tee_vp9.c $(VP9)/tv9_plat_ps3.c $(VP9)/tv9_spu_images.c $(sort $(wildcard $(HEVC)/*.c))
ALL_SRCS := $(PLAYER_SRCS) $(BLOCK_SRCS) $(TP_SRCS) $(abspath $(EXTRA_SRCS))
IN_SRCS  := $(filter $(ROOT)/%,$(ALL_SRCS))
EX_SRCS  := $(filter-out $(ROOT)/%,$(ALL_SRCS))
IN_OBJS  := $(patsubst $(ROOT)/%.c,$(OBJ)/%.o,$(IN_SRCS))
EX_OBJS  := $(foreach s,$(EX_SRCS),$(OBJ)/extra/$(notdir $(s:.c=.o)))

SHADER_DIR := $(CURDIR)/shaders
FPASM    := $(sort $(wildcard $(SHADER_DIR)/*.fpasm))
VPASM    := $(sort $(wildcard $(SHADER_DIR)/*.vpasm))
SHADERS  := $(patsubst $(SHADER_DIR)/%.fpasm,$(SHD)/%.fpo,$(FPASM)) $(patsubst $(SHADER_DIR)/%.vpasm,$(SHD)/%.vpo,$(VPASM))
SHADER_OBJS := $(addsuffix .o,$(SHADERS))

OFILES   := $(IN_OBJS) $(EX_OBJS) $(SHADER_OBJS)

# ---- flags --------------------------------------------------------------------------------------------------------
INCLUDES := $(foreach d,$(SRC_DIRS),-I$(PLAYER)/src/$(d)) -I$(PLAYER)/assets/gen -I$(VP9) -I$(HEVC) -I$(SHD) \
            $(TP_CFLAGS) $(LIBPSL1GHT_INC)
# (V0.0.2, public release) the sources' paths in the program (assert's __FILE__) relative, without the builder's home
# (GCC takes the last matching map: the general one first)
CFLAGS   := -O2 -Wall -Werror -std=gnu99 -mcpu=cell -DMP_PLAT_PS3=1 $(MACHDEP) $(INCLUDES) $(EXTRA_CFLAGS) \
            -ffile-prefix-map=$(HOME)/=~/ -ffile-prefix-map=$(ROOT)/=
LDFLAGS  := $(MACHDEP) -Wl,-Map,$(OUT)/$(TARGET).map
LIBS     := $(TP_LIBS) $(EXTRA_LIBS) -lrsx -lgcm_sys -laudio -lio -lsysutil -lsysmodule -lsysfs -lrt -llv2 -lm

.PHONY: all pkg elf self sources clean
all: pkg
pkg: $(OUT)/$(TARGET).pkg
elf: $(OUT)/$(TARGET).elf
self: $(OUT)/$(TARGET).self

sources:
	@for f in $(sort $(ALL_SRCS)) $(FPASM) $(VPASM) $(TP_LIBS); do echo "$${f#$(ROOT)/}"; done

# ---- compiling ----------------------------------------------------------------------------------------------------
# (every C file after the shaders: their headers <name>_fpo.h are written next to their objects)
$(IN_OBJS): $(OBJ)/%.o: $(ROOT)/%.c | $(SHADER_OBJS)
	@mkdir -p $(dir $@)
	@echo "$*.c"
	@$(CC) -MMD -MP $(CFLAGS) -c $< -o $@

# (the build's time in the log's first line - plat_ps3.c's __DATE__ / __TIME__ - is the build's: plat_ps3.o is made
#  again whenever another object is newer; else the log names the last time plat_ps3.c itself changed)
STAMP_OBJ := $(OBJ)/player/src/plat/ps3/plat_ps3.o
$(STAMP_OBJ): $(filter-out $(STAMP_OBJ),$(IN_OBJS) $(EX_OBJS))

define extra_rule
$(OBJ)/extra/$(notdir $(1:.c=.o)): $(1) | $(SHADER_OBJS)
	@mkdir -p $$(dir $$@)
	@echo "$(1)"
	@$$(CC) -MMD -MP $$(CFLAGS) -c $$< -o $$@
endef
$(foreach s,$(EX_SRCS),$(eval $(call extra_rule,$(s))))

$(SHD)/%.fpo: $(SHADER_DIR)/%.fpasm
	@mkdir -p $(dir $@)
	@echo "$(notdir $<)"
	@rm -f $@
	@$(BIN)/cgcomp -a -f $< $@ > $@.log 2>&1 || { cat $@.log; exit 1; }
	@test -s $@ || { echo "cgcomp wrote no $(notdir $@)"; cat $@.log; exit 1; }

$(SHD)/%.vpo: $(SHADER_DIR)/%.vpasm
	@mkdir -p $(dir $@)
	@echo "$(notdir $<)"
	@rm -f $@
	@$(BIN)/cgcomp -a -v $< $@ > $@.log 2>&1 || { cat $@.log; exit 1; }
	@test -s $@ || { echo "cgcomp wrote no $(notdir $@)"; cat $@.log; exit 1; }

# a program as data, as PSL1GHT's bin2o (symbols from the file name: shape.fpo -> shape_fpo, shape_fpo_end, _size);
# a static pattern rule, so that PSL1GHT's own %.fpo.o rule (which writes the header into the current folder) is not
# taken
$(SHADER_OBJS): $(SHD)/%.o: $(SHD)/%
	@cd $(SHD) && $(BIN)/bin2s -a 64 $(notdir $<) | $(AS) -o $(notdir $@)
	@n=$$(echo $(notdir $<) | sed -e 's/^\([0-9]\)/_\1/' | tr . _); h=$$(echo $(notdir $<) | tr . _).h; \
	 { echo "extern const u8 $${n}_end[];"; echo "extern const u8 $${n}[];"; echo "extern const u32 $${n}_size;"; } > $(SHD)/$$h

# ---- linking, the SELF files, the packages ------------------------------------------------------------------------
$(OUT)/$(TARGET).elf: $(OFILES)
	@echo "linking $(notdir $@) ($(words $(OFILES)) objects)"
	@$(CC) $(OFILES) $(LDFLAGS) $(LIBPSL1GHT_LIB) $(LIBS) -o $@

# (as PSL1GHT's rules: the stripped ELF with its PRX stubs resolved -> a CEX SELF, a fake SELF, the NPDRM EBOOT.BIN)
$(OUT)/$(TARGET).self: $(OUT)/$(TARGET).elf
	@echo "CEX self ... $(notdir $@)"
	@mkdir -p $(OUT)/stripped
	@$(STRIP) $< -o $(OUT)/stripped/$(TARGET).elf
	@$(BIN)/sprxlinker $(OUT)/stripped/$(TARGET).elf
	@$(BIN)/make_self $(OUT)/stripped/$(TARGET).elf $@ > /dev/null
	@$(BIN)/fself $(OUT)/stripped/$(TARGET).elf $(OUT)/$(TARGET).fake.self > /dev/null

$(OUT)/pkg/USRDIR/EBOOT.BIN: $(OUT)/$(TARGET).self
	@mkdir -p $(dir $@)
	@$(BIN)/make_self_npdrm $(OUT)/stripped/$(TARGET).elf $@ $(CONTENTID) > /dev/null
	@test -s $@

$(OUT)/pkg/PARAM.SFO: $(SFOXML) Makefile $(PLAYER)/src/core/mp_plat.h
	@mkdir -p $(dir $@)
	@$(BIN)/sfo --title "$(TITLE)" --appid "$(APPID)" -f $(SFOXML) $@ > /dev/null

$(OUT)/pkg/ICON0.PNG: $(ICON0)
	@mkdir -p $(dir $@)
	@cp $< $@

$(OUT)/pkg/PIC1.PNG: $(PIC1)
	@mkdir -p $(dir $@)
	@cp $< $@

$(OUT)/pkg/USRDIR/OFL.txt: $(OFL)
	@mkdir -p $(dir $@)
	@cp $< $@

$(OUT)/$(TARGET).pkg: $(OUT)/pkg/USRDIR/EBOOT.BIN $(OUT)/pkg/USRDIR/OFL.txt $(OUT)/pkg/PARAM.SFO $(OUT)/pkg/ICON0.PNG \
                      $(OUT)/pkg/PIC1.PNG
	@echo "building pkg ... $(notdir $@) ($(TITLE), $(APPID))"
	@$(BIN)/pkg --contentid $(CONTENTID) $(OUT)/pkg/ $@ > /dev/null
	@cp $@ $(OUT)/$(TARGET).gnpdrm.pkg
	@$(BIN)/package_finalize $(OUT)/$(TARGET).gnpdrm.pkg > /dev/null

clean:
	@echo clean ...
	@rm -rf $(OUT)

-include $(IN_OBJS:.o=.d) $(EX_OBJS:.o=.d)
