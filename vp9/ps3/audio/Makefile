# TEE VP9 SPU Test: the audio decoders for the PPU sound test, as static libraries built with ~/ps3dev's ppu-gcc
# (PSL1GHT flags). The sources are downloaded once by ../../tools/get_audio_src.sh into ~/Library/Caches/tee-audio-src
# (FAAD2 2.11.2, GPL-2.0-or-later: AAC; Opus 1.5.2, BSD-3-Clause) and only compiled from there.
SRC      ?= $(HOME)/Library/Caches/tee-audio-src
FAAD     := $(SRC)/faad2/faad2-2.11.2
OPUS     := $(SRC)/opus/opus-1.5.2
CC       := ppu-gcc
AR       := ppu-ar
CFLAGS   := -O2 -mcpu=cell -mhard-float -fmodulo-sched -ffunction-sections -fdata-sections -w
FAAD_DEF := -DHAVE_INTTYPES_H=1 -DHAVE_MEMCPY=1 -DHAVE_STRING_H=1 -DHAVE_STRINGS_H=1 -DHAVE_SYS_STAT_H=1 \
            -DHAVE_SYS_TYPES_H=1 -DPACKAGE_VERSION=\"2.11.2\" -DAPPLY_DRC -DHAVE_LRINTF=1 \
            -I$(FAAD)/include -I$(FAAD)/libfaad
OPUS_DEF := -DOPUS_BUILD -DVAR_ARRAYS -DHAVE_LRINTF=1 -DHAVE_LRINT=1 \
            -I$(OPUS)/include -I$(OPUS)/celt -I$(OPUS)/silk -I$(OPUS)/silk/float -I$(OPUS)
FAAD_C   := $(wildcard $(FAAD)/libfaad/*.c)
OPUS_C   := $(wildcard $(OPUS)/celt/*.c) $(wildcard $(OPUS)/silk/*.c) $(wildcard $(OPUS)/silk/float/*.c) \
            $(OPUS)/src/opus.c $(OPUS)/src/opus_decoder.c $(OPUS)/src/extensions.c
FAAD_O   := $(patsubst $(FAAD)/libfaad/%.c,build/faad/%.o,$(FAAD_C))
OPUS_O   := $(patsubst $(OPUS)/%.c,build/opus/%.o,$(OPUS_C))

all: build/libfaad2.a build/libopus.a

build/faad/%.o: $(FAAD)/libfaad/%.c
	@mkdir -p $(dir $@)
	@$(CC) $(CFLAGS) $(FAAD_DEF) -c $< -o $@
build/opus/%.o: $(OPUS)/%.c
	@mkdir -p $(dir $@)
	@$(CC) $(CFLAGS) $(OPUS_DEF) -c $< -o $@
build/libfaad2.a: $(FAAD_O)
	@rm -f $@
	@$(AR) rcs $@ $^
	@echo $@
build/libopus.a: $(OPUS_O)
	@rm -f $@
	@$(AR) rcs $@ $^
	@echo $@

.PHONY: all
