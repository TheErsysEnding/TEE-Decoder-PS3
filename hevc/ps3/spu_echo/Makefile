#---------------------------------------------------------------------------------
# spu_echo - the self-test's SPU programs of TEE HEVC SPU Test (after TEE VP9 SPU Test's spu/Makefile), and the model
# for the app's other SPU programs (spu_entropy, spu_pixel): copy this Makefile, change PROGRAM and drop the
# variant b lines.
#
# Builds $(BINDIR)/$(PROGRAM).bin (BINDIR is given by ../Makefile: ../build/spu), which ../Makefile links into the
# app as the array $(PROGRAM)_bin[] (header $(PROGRAM)_bin.h) - every .bin a folder ../spu_<name> builds there is
# linked in so. Here also $(PROGRAM)_b.bin, the same source as a second program (ECHO_VARIANT 2): the self-test runs
# both side by side and checks that every SPE runs the program it was started with.
# Headers shared with the PPU lie in this folder (echo_job.h); thp_plat.h (../source) gives the answer port and word.
#---------------------------------------------------------------------------------
.SUFFIXES:
ifeq ($(strip $(PSL1GHT)),)
$(error "Please set PSL1GHT in your environment. export PSL1GHT=<path>")
endif

include $(PSL1GHT)/spu_rules

PROGRAM		:=	spu_echo
TARGET		:=	tee-hevc-$(subst _,-,$(PROGRAM))
BUILD		:=	build
SOURCES		:=	source
INCLUDES	:=	. ../source

SPUOPT		?=
CFLAGS		=	-O2 -Wall -std=gnu99 $(MACHDEP) $(SPUOPT) $(INCLUDE)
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
	@rm -fr $(BUILD) $(BINDIR)/$(PROGRAM).bin $(BINDIR)/$(PROGRAM)_b.bin

else

DEPENDS	:= $(OFILES:.o=.d) $(OFILES:.o=_b.d)

all: $(BINDIR)/$(PROGRAM).bin $(BINDIR)/$(PROGRAM)_b.bin

$(BINDIR)/$(PROGRAM).bin: $(OUTPUT).elf
	@cp $< $@

$(OUTPUT).elf: $(OFILES)

# variant b: every object again with -DECHO_VARIANT=2, linked into a second program
$(BINDIR)/$(PROGRAM)_b.bin: $(OUTPUT)-b.elf
	@cp $< $@

$(OUTPUT)-b.elf: $(OFILES:.o=_b.o)
	@echo linking ... $(notdir $@)
	@$(LD) $^ $(LDFLAGS) $(LIBPATHS) $(LIBS) -o $@

%_b.o: %.c
	@echo $(notdir $<) "(variant b)"
	@$(CC) -MMD -MP -MF $(DEPSDIR)/$*_b.d $(CFLAGS) -DECHO_VARIANT=2 -c $< -o $@

-include $(DEPENDS)

endif
