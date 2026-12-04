#---------------------------------------------------------------------------------
# SPU program of TEE VP9 SPU Test (after TEE CABAC SPU Test's spu/Makefile). Builds ../data/spu_pixel.bin (the pixel stage).
# libvpx.s pixel functions (../../common/vp9_refdsp.c) and the tables are included by source/main.c.
#---------------------------------------------------------------------------------
.SUFFIXES:
ifeq ($(strip $(PSL1GHT)),)
$(error "Please set PSL1GHT in your environment. export PSL1GHT=<path>")
endif

include $(PSL1GHT)/spu_rules

# (3.82, M3.7) make VARIANT=produktiv: the building block's program (no self-test, no C fallbacks, -DTVP9_PIX_PRODUCTION=1)
# as ../data/spu_pixel_prod.bin; without: the test app's program (self-test, C fallbacks) as ../data/spu_pixel.bin
ifeq ($(VARIANT),produktiv)
TARGET		:=	tee-vp9-spu-pixel-prod
BUILD		:=	build-prod
VFLAGS		:=	-DTVP9_PIX_PRODUCTION=1
BINOUT		:=	spu_pixel_prod.bin
else
TARGET		:=	tee-vp9-spu-pixel
BUILD		:=	build
VFLAGS		:=
BINOUT		:=	spu_pixel.bin
endif
export VARIANT
SOURCES		:=	source
INCLUDES	:=	../source ../../common

# VP9_PB_BUILD: source/main.c's copy with measured branch probabilities (source/main_pb.inc, made by
# tools/pb_profile_pixel.sh); make PB= builds the plain main.c
PB			?=	-DVP9_PB_BUILD
CFLAGS		=	-O2 -Wall -std=gnu99 $(PB) $(VFLAGS) $(MACHDEP) $(INCLUDE)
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

../../data/$(BINOUT): $(OUTPUT).elf
	@cp $< $@

$(OUTPUT).elf: $(OFILES)

-include $(DEPENDS)

endif
