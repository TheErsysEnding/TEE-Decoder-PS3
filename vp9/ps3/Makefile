#---------------------------------------------------------------------------------
# TEE VP9 SPU Test - PSL1GHT build (after TEE CABAC SPU Test's Makefile). Toolchain: ~/ps3dev (GCC 13), set by
# ./build.sh. "make pkg" builds the installable .pkg. spu/ is the SPU program, built first and linked in as spu.bin.
# From ../common only the parse stage (the PPU's comparison run and the superframe split) and its tables.
#---------------------------------------------------------------------------------
.SUFFIXES:
ifeq ($(strip $(PSL1GHT)),)
$(error "Please set PSL1GHT in your environment. export PSL1GHT=<path>")
endif

include $(PSL1GHT)/ppu_rules

TARGET		:=	tee-vp9-spu-test
BUILD		:=	build
SOURCES		:=	source
INCLUDES	:=	source ../common ../opus
DATA		:=	data

TITLE		:=	TEE VP9 SPU Test
APPID		:=	TEEVP9SP1
CONTENTID	:=	UP0001-$(APPID)_00-0000000000000000

ICON0		:=	$(CURDIR)/assets/ICON0.PNG

# PPUOPT: extra flags for a diagnostic build, e.g. ./build.sh pkg PPUOPT=-DRSX_EMIT_CHECK (touch the sources it concerns)
CFLAGS		=	-O2 -Wall -std=gnu99 -mcpu=cell -DTV9_RSX $(PPUOPT) $(MACHDEP) $(INCLUDE)
CXXFLAGS	=	$(CFLAGS)

LDFLAGS		=	$(MACHDEP) -Wl,-Map,$(notdir $@).map

# the sound test's decoders (audio/Makefile: FAAD2 and Opus, built from ~/Library/Caches/tee-audio-src)
AUDIO_SRC	:=	$(HOME)/Library/Caches/tee-audio-src
LIBS	:=	-lfaad2 -lopus -lrsx -lgcm_sys -lio -lsysutil -lsysmodule -lrt -llv2 -lm

LIBDIRS	:=

ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT	:=	$(CURDIR)/$(TARGET)

export VPATH	:=	$(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) $(CURDIR)/../common $(CURDIR)/../opus \
					$(foreach dir,$(DATA),$(CURDIR)/$(dir))

export DEPSDIR	:=	$(CURDIR)/$(BUILD)

export BUILDDIR	:=	$(CURDIR)/$(BUILD)

CFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c))) vp9_parse.c vp9_tables.c vp9_rsxmc.c tee_opus.c   # (tee_opus.c: ../opus, the Opus building block)
BINFILES	:=	spu.bin spu_pixel.bin w2.fpo vp_w2.vpo vp_w2c.vpo w2a.fpo vp_w2a.vpo vp_w2ca.vpo w3.fpo w3a.fpo w3t.fpo w3ta.fpo w3k.fpo cp.fpo yuv.fpo   # (the W2 programs: rsx-probe, built with cgcomp -a)

export LD	:=	$(CC)

export OFILES	:=	$(addsuffix .o,$(BINFILES)) $(CFILES:.c=.o)

export INCLUDE	:=	$(foreach dir,$(INCLUDES), -I$(CURDIR)/$(dir)) \
					-I$(AUDIO_SRC)/faad2/faad2-2.11.2/include -I$(AUDIO_SRC)/opus/opus-1.5.2/include \
					$(LIBPSL1GHT_INC) \
					-I$(CURDIR)/$(BUILD)

export LIBPATHS	:=	-L$(CURDIR)/audio/build $(LIBPSL1GHT_LIB)

.PHONY: $(BUILD) bin clean pkg

$(BUILD): bin
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

bin:
	@mkdir -p $(DATA)
	@$(MAKE) --no-print-directory -C audio
	@$(MAKE) --no-print-directory -C spu
	@$(MAKE) --no-print-directory -C spu_pixel
	@$(MAKE) --no-print-directory -C spu_pixel VARIANT=produktiv   # (3.82) the building block's program

clean:
	@echo clean ...
	@$(MAKE) --no-print-directory -C spu clean
	@$(MAKE) --no-print-directory -C spu_pixel clean
	@$(MAKE) --no-print-directory -C spu_pixel VARIANT=produktiv clean
	@rm -fr $(BUILD) $(OUTPUT).elf $(OUTPUT).self $(OUTPUT)*.pkg $(DATA)/spu.bin

pkg:	$(BUILD) $(OUTPUT).pkg

else

DEPENDS	:=	$(OFILES:.o=.d)

$(OUTPUT).self: $(OUTPUT).elf
$(OUTPUT).elf:	$(OFILES)

# spu.bin.o and spu_pixel.bin.o also write spu_bin.h and spu_pixel_bin.h, which test.c includes; the W2 programs'
# objects w2_fpo.h and vp_w2_vpo.h, which rsx_mc.c includes
test.o: spu.bin.o spu_pixel.bin.o
rsx_mc.o: w2.fpo.o vp_w2.vpo.o vp_w2c.vpo.o w2a.fpo.o vp_w2a.vpo.o vp_w2ca.vpo.o w3.fpo.o w3a.fpo.o w3t.fpo.o w3ta.fpo.o w3k.fpo.o cp.fpo.o

%.fpo.o	:	%.fpo
	@echo $(notdir $<)
	@$(bin2o)

%.vpo.o	:	%.vpo
	@echo $(notdir $<)
	@$(bin2o)

%.bin.o	:	%.bin
	@echo $(notdir $<)
	@$(bin2o)

-include $(DEPENDS)

endif
