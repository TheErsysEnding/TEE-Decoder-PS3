#---------------------------------------------------------------------------------
# TEE Decoder - PSL1GHT build (after TEE Pixel SPU Test's Makefile). Toolchain: ~/ps3dev (GCC 13), set by
# ./build.sh, which also builds from a copy without spaces in its path. "make pkg" builds the .pkg.
# spu_cabac/ and spu_pixel/ are the SPU programs, built first; tools/bin2c.py makes them into
# data/td_spu_images.c (C arrays: what an app gets with the building block). The CABAC benchmark's two
# extra variants (TDEC_BENCH, the test app only) are linked in as data by bin2o; shaders/ holds the RSX
# programs as assembly, made into .fpo / .vpo by cgcomp -a. ../common holds the parser, the DPB and the
# reconstruction, shared with the Mac.
#---------------------------------------------------------------------------------
.SUFFIXES:
ifeq ($(strip $(PSL1GHT)),)
$(error "Please set PSL1GHT in your environment. export PSL1GHT=<path>")
endif

include $(PSL1GHT)/ppu_rules

TARGET		:=	tee-decoder
BUILD		:=	build
SOURCES		:=	source
INCLUDES	:=	source ../common
DATA		:=	data

TITLE		:=	TEE Decoder Test
APPID		:=	TEEDECOD1
CONTENTID	:=	UP0001-$(APPID)_00-0000000000000000

ICON0		:=	$(CURDIR)/assets/ICON0.PNG

CFLAGS		=	-O2 -Wall -std=gnu99 -mcpu=cell -DTDEC_BENCH $(MACHDEP) $(INCLUDE)
CXXFLAGS	=	$(CFLAGS)

LDFLAGS		=	$(MACHDEP) -Wl,-Map,$(notdir $@).map

LIBS	:=	-lrsx -lgcm_sys -lio -lsysutil -lsysmodule -lrt -llv2 -lm

LIBDIRS	:=

ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT	:=	$(CURDIR)/$(TARGET)

export VPATH	:=	$(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) $(CURDIR)/../common \
					$(foreach dir,$(DATA),$(CURDIR)/$(dir))

export DEPSDIR	:=	$(CURDIR)/$(BUILD)

export BUILDDIR	:=	$(CURDIR)/$(BUILD)

CFILES		:=	$(filter-out plat_cell.c,$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))) h264_hdr.c dpb.c td_spu_images.c
BINFILES	:=	spu_cabac_v0.bin spu_cabac_prof.bin yuv_fp.fpo quad_vp.vpo

export LD	:=	$(CC)

export OFILES	:=	$(addsuffix .o,$(BINFILES)) $(CFILES:.c=.o)

export INCLUDE	:=	$(foreach dir,$(INCLUDES), -I$(CURDIR)/$(dir)) \
					$(LIBPSL1GHT_INC) \
					-I$(CURDIR)/$(BUILD)

export LIBPATHS	:=	$(LIBPSL1GHT_LIB)

.PHONY: $(BUILD) bin clean pkg

$(BUILD): bin
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

bin:
	@mkdir -p $(DATA)
	@$(MAKE) --no-print-directory -C spu_cabac
	@$(MAKE) --no-print-directory -C spu_cabac VARIANT=v0
	@$(MAKE) --no-print-directory -C spu_cabac VARIANT=prof
	@$(MAKE) --no-print-directory -C spu_pixel
	@python3 tools/bin2c.py $(DATA)/td_spu_images.c tdec_spu_cabac=$(DATA)/spu_cabac.bin tdec_spu_pixel=$(DATA)/spu_pixel.bin
	@$(CGCOMP) -f -a shaders/yuv_fp.asm $(DATA)/yuv_fp.fpo
	@$(CGCOMP) -v -a shaders/quad_vp.asm $(DATA)/quad_vp.vpo

clean:
	@echo clean ...
	@$(MAKE) --no-print-directory -C spu_cabac clean
	@$(MAKE) --no-print-directory -C spu_cabac VARIANT=v0 clean
	@$(MAKE) --no-print-directory -C spu_cabac VARIANT=prof clean
	@$(MAKE) --no-print-directory -C spu_pixel clean
	@rm -fr $(BUILD) $(OUTPUT).elf $(OUTPUT).self $(OUTPUT)*.pkg $(DATA)

pkg:	$(BUILD) $(OUTPUT).pkg

else

DEPENDS	:=	$(OFILES:.o=.d)

$(OUTPUT).self: $(OUTPUT).elf
$(OUTPUT).elf:	$(OFILES)

# the .o of the data also write the headers the sources include
plat_ps3.o: spu_cabac_v0.bin.o spu_cabac_prof.bin.o
gfx.o: yuv_fp.fpo.o quad_vp.vpo.o

%.bin.o	:	%.bin
	@echo $(notdir $<)
	@$(bin2o)

%.fpo.o	:	%.fpo
	@echo $(notdir $<)
	@$(bin2o)

%.vpo.o	:	%.vpo
	@echo $(notdir $<)
	@$(bin2o)

-include $(DEPENDS)

endif
