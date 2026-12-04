#---------------------------------------------------------------------------------------------------------------------
# player/tests/render/ps3/Makefile - the renderer's PS3 test program (leaf 1.2; run by ../ps3_build.sh, which makes
# ../out/gen/test_fonts.c first). Toolchain: ~/ps3dev only (ppu-gcc 13, cgcomp, bin2s, make_self, make_self_npdrm).
#
# The renderer (src/render/*.c, src/plat/ps3/render_rsx.c) with the flags of the player's build (player/ps3/Makefile,
# leaf 1.5: -O2 -Wall -Werror -std=gnu99 -mcpu=cell -DMP_PLAT_PS3=1), the RSX programs of player/ps3/shaders assembled
# and linked as data the same way (cgcomp -a; bin2s -a 64; <name>_fpo.h / <name>_vpo.h declaring <name>_fpo[]), the
# test scenes and fonts, and ps3_test.c (main and the two mp_plat functions the renderer uses).
#
# Products in ../out/ps3: render-test.elf, render-test.self (RPCS3 boots it), render-test.fake.self, EBOOT.BIN (an NPDRM
# SELF with the player's content id UP0001-TEEM00001_00-..., to run in the player's slot on the console).
#---------------------------------------------------------------------------------------------------------------------
.SUFFIXES:
.DELETE_ON_ERROR:

PS3DEV   := $(HOME)/ps3dev
PSL1GHT  := $(PS3DEV)
export PS3DEV PSL1GHT
include $(PSL1GHT)/ppu_rules

HERE     := $(abspath $(CURDIR))
T        := $(abspath $(HERE)/..)
P        := $(abspath $(HERE)/../../..)
OUT      := $(T)/out/ps3
OBJ      := $(OUT)/obj
SHD      := $(OUT)/shaders
TARGET   := render-test
CONTENTID:= UP0001-TEEM00001_00-0000000000000000

BIN      := $(PS3DEV)/bin
CC       := $(PS3DEV)/ppu/bin/ppu-gcc
PPUAS    := $(PS3DEV)/ppu/bin/ppu-as
PPUSTRIP := $(PS3DEV)/ppu/bin/ppu-strip

SRCS     := $(P)/src/render/render.c $(P)/src/render/text.c $(P)/src/plat/ps3/render_rsx.c $(T)/scenes.c \
            $(HERE)/ps3_test.c $(T)/out/gen/test_fonts.c
OBJS     := $(addprefix $(OBJ)/,$(notdir $(SRCS:.c=.o)))
SHADER_DIR := $(P)/ps3/shaders
FPASM    := $(sort $(wildcard $(SHADER_DIR)/*.fpasm))
VPASM    := $(sort $(wildcard $(SHADER_DIR)/*.vpasm))
SHADERS  := $(patsubst $(SHADER_DIR)/%.fpasm,$(SHD)/%.fpo,$(FPASM)) $(patsubst $(SHADER_DIR)/%.vpasm,$(SHD)/%.vpo,$(VPASM))
SHADER_OBJS := $(addsuffix .o,$(SHADERS))

CFLAGS   := -O2 -Wall -Werror -std=gnu99 -mcpu=cell -DMP_PLAT_PS3=1 $(MACHDEP) -I$(P)/src/core -I$(P)/src/render -I$(T) \
            -I$(SHD) $(LIBPSL1GHT_INC)
LIBS     := -lrsx -lgcm_sys -lsysutil -lio -lsysmodule -lrt -llv2 -lm

.PHONY: all shaders
all: $(OUT)/$(TARGET).self $(OUT)/EBOOT.BIN
shaders: $(SHADERS)

vpath %.c $(P)/src/render $(P)/src/plat/ps3 $(T) $(HERE) $(T)/out/gen

$(OBJ)/%.o: %.c | $(SHADER_OBJS)
	@mkdir -p $(OBJ)
	@echo "$(notdir $<)"
	@$(CC) -MMD -MP $(CFLAGS) -c $< -o $@

$(SHD)/%.fpo: $(SHADER_DIR)/%.fpasm
	@mkdir -p $(SHD)
	@: > $@
	@$(BIN)/cgcomp -a -f $< $@ > $@.log 2>&1 || { cat $@.log; exit 1; }
	@test -s $@ || { echo "cgcomp wrote no $(notdir $@)"; cat $@.log; exit 1; }

$(SHD)/%.vpo: $(SHADER_DIR)/%.vpasm
	@mkdir -p $(SHD)
	@: > $@
	@$(BIN)/cgcomp -a -v $< $@ > $@.log 2>&1 || { cat $@.log; exit 1; }
	@test -s $@ || { echo "cgcomp wrote no $(notdir $@)"; cat $@.log; exit 1; }

# a program as data (as PSL1GHT's bin2o and player/ps3/Makefile: shape.fpo -> shape_fpo[], shape_fpo_end[], _size)
$(SHADER_OBJS): $(SHD)/%.o: $(SHD)/%
	@cd $(SHD) && $(BIN)/bin2s -a 64 $(notdir $<) | $(PPUAS) -o $(notdir $@)
	@n=$$(echo $(notdir $<) | sed -e 's/^\([0-9]\)/_\1/' | tr . _); h=$$(echo $(notdir $<) | tr . _).h; \
	 { echo "extern const u8 $${n}_end[];"; echo "extern const u8 $${n}[];"; echo "extern const u32 $${n}_size;"; } > $(SHD)/$$h

$(OUT)/$(TARGET).elf: $(OBJS) $(SHADER_OBJS)
	@echo "linking $(notdir $@)"
	@$(CC) $(OBJS) $(SHADER_OBJS) $(MACHDEP) -Wl,-Map,$(OUT)/$(TARGET).map $(LIBPSL1GHT_LIB) $(LIBS) -o $@

$(OUT)/$(TARGET).self: $(OUT)/$(TARGET).elf
	@mkdir -p $(OUT)/stripped
	@$(PPUSTRIP) $< -o $(OUT)/stripped/$(TARGET).elf
	@$(BIN)/sprxlinker $(OUT)/stripped/$(TARGET).elf
	@$(BIN)/make_self $(OUT)/stripped/$(TARGET).elf $@ > /dev/null
	@$(BIN)/fself $(OUT)/stripped/$(TARGET).elf $(OUT)/$(TARGET).fake.self > /dev/null
	@test -s $@

$(OUT)/EBOOT.BIN: $(OUT)/$(TARGET).self
	@$(BIN)/make_self_npdrm $(OUT)/stripped/$(TARGET).elf $@ $(CONTENTID) > /dev/null
	@test -s $@

-include $(OBJS:.o=.d)
