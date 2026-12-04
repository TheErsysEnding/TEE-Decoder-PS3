#---------------------------------------------------------------------------------
# spu_entropy - the entropy SPU program of TEE HEVC SPU Test (stage 1: CABAC, CTU syntax, motion, BS of one slice
# segment per job; after spu_echo/Makefile and TEE VP9 SPU Test's spu/Makefile).
#
# Builds $(BINDIR)/spu_entropy.bin (BINDIR from ../Makefile: ../build/spu), linked into the app as spu_entropy_bin[].
# source/main.c includes the shared parser sources of ../../common (hevc_cabac.c, hevc_mv.c, hevc_bs.c, hevc_ctu.c)
# in their SPU build (HEVC_SPU, HEVC_NB_WINDOW); the job layout is ../../common/hevc_ejob.h, the answer word
# ../source/thp_plat.h. -fstack-usage writes build/main.su (hevc/tools/check_spu_entropy.mjs reads it).
# SPUOPT: extra flags for a diagnostic build (e.g. SPUOPT=-O3).
#---------------------------------------------------------------------------------
.SUFFIXES:
ifeq ($(strip $(PSL1GHT)),)
$(error "Please set PSL1GHT in your environment. export PSL1GHT=<path>")
endif

include $(PSL1GHT)/spu_rules

PROGRAM		:=	spu_entropy
TARGET		:=	tee-hevc-$(subst _,-,$(PROGRAM))
BUILD		:=	build
SOURCES		:=	source
INCLUDES	:=	. ../source ../../common

SPUOPT		?=
CFLAGS		=	-O2 -Wall -Wextra -Wno-unused-parameter -std=gnu99 -ffunction-sections -fdata-sections \
				-fstack-usage $(MACHDEP) $(SPUOPT) $(INCLUDE)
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
