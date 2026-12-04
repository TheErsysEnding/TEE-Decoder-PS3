#---------------------------------------------------------------------------------
# TEE HEVC SPU Test - PSL1GHT build (after TEE VP9 SPU Test's Makefile). Toolchain: ~/ps3dev (GCC 13 PPU, GCC 9.5
# SPU), set by build.sh - run that ("sh hevc/ps3/build.sh"), not make alone. "make pkg" builds the .self files and
# the installable .pkg (and build/pkg/USRDIR/EBOOT.BIN, which tools/ps3_cycle.sh --deploy puts on the console).
#
# What goes in, without editing this file:
#   - every .c file in source/ (so the stage-1 flow's stage1.c is linked once it is there);
#   - the SPU programs: every folder spu_<name>/ with a Makefile (spu_echo/ is the model) builds
#     build/spu/spu_<name>.bin, linked in as const u8 spu_<name>_bin[] with the header spu_<name>_bin.h; the
#     programs' folders are on the include path (their job headers);
#   - modules of ../common: a source file names them in a comment line "THP_COMMON" + ":" + the file names, e.g.
#     THP_COMMON: hevc_bits.c hevc_ps.c   (each must exist in ../common; ../common is on the include path).
# Build products stay out of git (.gitignore: build/, *.elf, *.self, *.pkg, *.map).
#---------------------------------------------------------------------------------
.SUFFIXES:
ifeq ($(strip $(PSL1GHT)),)
$(error "Please set PSL1GHT in your environment. export PSL1GHT=<path>")
endif

include $(PSL1GHT)/ppu_rules

TARGET		:=	tee-hevc-spu-test
BUILD		:=	build
SOURCES		:=	source
SPUDIRS		:=	$(sort $(patsubst %/Makefile,%,$(wildcard spu_*/Makefile)))
INCLUDES	:=	source ../common $(SPUDIRS)

TITLE		:=	TEE HEVC SPU Test
APPID		:=	TEEHEVC01
CONTENTID	:=	UP0001-$(APPID)_00-0000000000000000

ICON0		:=	$(CURDIR)/assets/ICON0.PNG

# PPUOPT: extra flags for a diagnostic build, e.g. sh build.sh fast PPUOPT=-DSOMETHING (touch what it concerns)
# THEVC_IMAGES_APP: tee_hevc.c takes the SPU programs from bin2o's arrays (spu_<name>_bin.h)
CFLAGS		=	-O2 -Wall -std=gnu99 -mcpu=cell -DTHEVC_IMAGES_APP $(PPUOPT) $(MACHDEP) $(INCLUDE)
CXXFLAGS	=	$(CFLAGS)

LDFLAGS		=	$(MACHDEP) -Wl,-Map,$(notdir $@).map

LIBS	:=	-lio -lsysutil -lsysmodule -lrt -llv2 -lm

ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT	:=	$(CURDIR)/$(TARGET)

export SPUBIN	:=	$(CURDIR)/$(BUILD)/spu

export VPATH	:=	$(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) $(CURDIR)/../common $(SPUBIN)

export DEPSDIR	:=	$(CURDIR)/$(BUILD)

export BUILDDIR	:=	$(CURDIR)/$(BUILD)

CFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
COMMON		:=	$(sort $(foreach f,$(wildcard $(SOURCES)/*.c),$(shell sed -n 's/.*THP_COMMON:\([^*]*\).*/\1/p' $(f))))
$(foreach c,$(COMMON),$(if $(wildcard ../common/$(c)),,$(error THP_COMMON: ../common/$(c) is not there)))
$(foreach c,$(COMMON),$(if $(filter $(c),$(CFILES)),$(error THP_COMMON: $(c) is in source/ too)))
BINFILES	:=	$(addsuffix .bin,$(SPUDIRS))

export LD	:=	$(CC)

export BINOFILES	:=	$(addsuffix .o,$(BINFILES))
export COFILES		:=	$(CFILES:.c=.o) $(COMMON:.c=.o)
export OFILES		:=	$(BINOFILES) $(COFILES)

export INCLUDE	:=	$(foreach dir,$(INCLUDES), -I$(CURDIR)/$(dir)) \
					$(LIBPSL1GHT_INC) \
					-I$(CURDIR)/$(BUILD)

export LIBPATHS	:=	$(LIBPSL1GHT_LIB)

.PHONY: $(BUILD) bin clean pkg

$(BUILD): bin
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

bin:
	@mkdir -p $(SPUBIN)
	@for d in $(SPUDIRS); do $(MAKE) --no-print-directory -C $$d BINDIR=$(SPUBIN) || exit 1; done

clean:
	@echo clean ...
	@for d in $(SPUDIRS); do $(MAKE) --no-print-directory -C $$d BINDIR=$(SPUBIN) clean || exit 1; done
	@rm -fr $(BUILD) $(OUTPUT).elf $(OUTPUT).self $(OUTPUT).fake.self $(OUTPUT).pkg $(OUTPUT).gnpdrm.pkg

pkg:	$(BUILD) $(OUTPUT).pkg

else

DEPENDS	:=	$(OFILES:.o=.d)

$(OUTPUT).self: $(OUTPUT).elf
$(OUTPUT).elf:	$(OFILES)

# bin2o writes spu_<name>_bin.h next to spu_<name>.bin.o: the C files may include it
$(COFILES): | $(BINOFILES)

%.bin.o	:	%.bin
	@echo $(notdir $<)
	@$(bin2o)

-include $(DEPENDS)

endif
