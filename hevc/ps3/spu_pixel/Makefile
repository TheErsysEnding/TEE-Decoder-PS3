#---------------------------------------------------------------------------------
# spu_pixel - the pixel SPU program of TEE HEVC SPU Test (stage 2: prediction, residuals, deblocking and SAO of the CTB
# rows of one picture per job; after spu_entropy/Makefile and TEE VP9 SPU Test's spu_pixel/Makefile).
#
# Builds $(BINDIR)/spu_pixel.bin (BINDIR from ../Makefile: ../build/spu), linked into the app as spu_pixel_bin[].
# source/main.c and its kernel headers (px_*.h) are the program; the job layout is ../../common/hevc_pjob.h, the
# answer word ../source/thp_plat.h. -fstack-usage writes build/main.su (hevc/tools/check_spu_pixel.mjs reads it).
# SPUOPT: extra flags for a diagnostic build (e.g. SPUOPT=-O3).
#---------------------------------------------------------------------------------
.SUFFIXES:
ifeq ($(strip $(PSL1GHT)),)
$(error "Please set PSL1GHT in your environment. export PSL1GHT=<path>")
endif

include $(PSL1GHT)/spu_rules

PROGRAM		:=	spu_pixel
TARGET		:=	tee-hevc-$(subst _,-,$(PROGRAM))
BUILD		:=	build
SOURCES		:=	source
INCLUDES	:=	. source ../source ../../common

SPUOPT		?=
# -fsched2-use-superblocks: the second scheduling pass over superblocks (across the not-taken side of branches) - the
# leaf 1.4.4 emulator table: 1.5 % fewer cycles; -mhint-max-nops=4: up to 4 nops to bring a branch hint early enough
# (11 cycles before its branch; spu-gcc's default 2): 0.5 % fewer
CFLAGS		=	-O2 -fsched2-use-superblocks -mhint-max-nops=4 -Wall -Wextra -Wno-unused-parameter -std=gnu99 -ffunction-sections \
				-fdata-sections -fstack-usage $(MACHDEP) $(SPUOPT) $(INCLUDE)
CXXFLAGS	=	$(CFLAGS)

LDFLAGS		=	$(MACHDEP) -Wl,--gc-sections -Wl,-Map,$(notdir $@).map

LIBS	:= -lsputhread

ifneq ($(BUILD),$(notdir $(CURDIR)))

export BINDIR	?=	$(CURDIR)/../build/spu
export OUTPUT	:=	$(CURDIR)/$(BUILD)/$(TARGET)
export VPATH	:=	$(foreach dir,$(SOURCES),$(CURDIR)/$(dir))
export DEPSDIR	:=	$(CURDIR)/$(BUILD)
export BUILDDIR	:=	$(CURDIR)/$(BUILD)

CFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))

export LD	:=	$(CC)

export OFILES	:=	$(CFILES:.c=.o)

export INCLUDE	:=	$(foreach dir,$(INCLUDES), -I$(CURDIR)/$(dir)) \
					$(LIBPSL1GHT_INC) \
					-I$(CURDIR)/$(BUILD)

export LIBPATHS	:=	$(LIBPSL1GHT_LIB)

.PHONY: $(BUILD) clean

$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@mkdir -p $(BINDIR)
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

clean:
	@echo clean $(PROGRAM) ...
	@rm -fr $(BUILD) $(BINDIR)/$(PROGRAM).bin

else

DEPENDS	:= $(OFILES:.o=.d)

all: $(BINDIR)/$(PROGRAM).bin

$(BINDIR)/$(PROGRAM).bin: $(OUTPUT).elf
	@cp $< $@

$(OUTPUT).elf: $(OFILES)

-include $(DEPENDS)

endif
