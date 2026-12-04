#---------------------------------------------------------------------------------
# SPU program of TEE VP9 SPU Test (after TEE CABAC SPU Test's spu/Makefile). Builds ../data/spu.bin.
# The parser (../../common/vp9_parse.c) and its tables are included by source/main.c, with the SPU's memory hooks.
#---------------------------------------------------------------------------------
.SUFFIXES:
ifeq ($(strip $(PSL1GHT)),)
$(error "Please set PSL1GHT in your environment. export PSL1GHT=<path>")
endif

include $(PSL1GHT)/spu_rules

TARGET		:=	tee-vp9-spu
BUILD		:=	build
SOURCES		:=	source
INCLUDES	:=	../source ../../common

# VP9_PB_BUILD: the parser with measured branch probabilities (common/vp9_parse_pb.c, made by tools/pb_profile.sh);
# make PB= builds the plain common/vp9_parse.c
PB			?=	-DVP9_PB_BUILD
SPUOPT		?=
CFLAGS		=	-O2 -Wall -std=gnu99 $(PB) $(MACHDEP) $(SPUOPT) $(INCLUDE)
CXXFLAGS	=	$(CFLAGS)

LDFLAGS		=	$(MACHDEP) -Wl,--gc-sections -Wl,-Map,$(notdir $@).map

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

../../data/spu.bin: $(OUTPUT).elf
	@cp $< $@

$(OUTPUT).elf: $(OFILES)

-include $(DEPENDS)

endif
