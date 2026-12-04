#---------------------------------------------------------------------------------
# TEE Decoder, cabac SPU program (after TEE Pixel SPU Test's spu/Makefile). Builds ../data/spu_cabac.bin.
# The shared sources in ../../common are included by source/main.c, so they inline into the job.
# VARIANT=v0 builds the frozen parser (spu_cabac_v0.bin), VARIANT=prof the tuned one with profile timers
# (spu_cabac_prof.bin): the console benchmark's other two SPEs.
#---------------------------------------------------------------------------------
.SUFFIXES:
ifeq ($(strip $(PSL1GHT)),)
$(error "Please set PSL1GHT in your environment. export PSL1GHT=<path>")
endif

include $(PSL1GHT)/spu_rules

ifeq ($(VARIANT),)
TARGET		:=	tee-decoder-cabac
BUILD		:=	build
SUFFIX		:=
VFLAGS		:=
else
TARGET		:=	tee-decoder-cabac-$(VARIANT)
BUILD		:=	build_$(VARIANT)
SUFFIX		:=	_$(VARIANT)
ifeq ($(VARIANT),v0)
VFLAGS		:=	-DCABAC_V0
else
VFLAGS		:=	-DCABAC_PROFILE
endif
endif
export VARIANT
SOURCES		:=	source
INCLUDES	:=	../source ../../common

CFLAGS		=	-O2 -Wall -std=gnu99 $(VFLAGS) $(MACHDEP) $(INCLUDE)
CXXFLAGS	=	$(CFLAGS)

LDFLAGS		=	$(MACHDEP) -Wl,-Map,$(notdir $@).map

LIBS	:= -lsputhread

ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT	:=	$(CURDIR)/$(TARGET)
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
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

clean:
	@echo clean ...
	@rm -fr $(BUILD) $(OUTPUT).elf

else

DEPENDS	:= $(OFILES:.o=.d)

../../data/spu_cabac$(SUFFIX).bin: $(OUTPUT).elf
	@cp $< $@

$(OUTPUT).elf: $(OFILES)

-include $(DEPENDS)

endif
