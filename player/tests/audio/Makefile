# player/tests/audio - the sound part's tests on the Mac (make -s -C player/tests/audio <target>):
#   adec      leaf 1.4 G1 / leaf 2.2 G4 / leaf 2.5 G4: the decoders against ffmpeg (media from mkmedia.sh and, V0.0.2,
#             the sound files of tools/media/mkaudio.sh read through the demuxer; PCM in every format; MP3, FLAC and
#             Vorbis as the player plays them) -> "ADEC OK"
#   resample  G2: the resampler's tones, sweeps, images, delay                 -> "RESAMPLE OK"
#   astream   G3: the stream's clock against a simulated device                -> "ASTREAM OK"
#   mixer     G4: the mixer (simulated device) and the Mac device (WAV)        -> "MIXER OK"
# They link the sound sources with their own mp_plat stand-in (plat_stub.c) - not leaf 1.5's plat_mac.c. The
# libraries: ../../third_party/build/mac (made by build_libs.sh when missing). Everything built goes to build/.
ROOT    := ../..
B       := build
LIBDIR  := $(ROOT)/third_party/build/mac
CC      := cc
CFLAGS  := -std=gnu99 -O2 -Wall -Wextra -Werror -I$(ROOT)/src/core -I$(ROOT)/src/audio \
           -I$(ROOT)/third_party/tee_opus -I$(LIBDIR)/include
TPLIBS  := $(LIBDIR)/lib/libopus.a $(LIBDIR)/lib/libfaad2.a $(LIBDIR)/lib/libminimp3.a $(LIBDIR)/lib/libdrflac.a \
           $(LIBDIR)/lib/libstbvorbis.a
LIBS    := $(TPLIBS) -lm -lpthread
AUD     := $(ROOT)/src/audio
HDRS    := $(wildcard $(ROOT)/src/core/*.h) $(AUD)/audio_int.h plat_stub.h test_sounds.h media.h
ASSETS  := $(wildcard $(ROOT)/assets/gen/mp_sounds.c)

.PHONY: adec resample astream mixer all libs media
all: adec resample astream mixer

$(TPLIBS):
	@sh $(ROOT)/third_party/build_libs.sh mac > /dev/null

DMX     := $(wildcard $(ROOT)/src/demux/*.c)
DMXH    := $(wildcard $(ROOT)/src/demux/*.h)

$(B)/test_adec: test_adec.c media.c plat_stub.c plat_files.c $(AUD)/adec.c $(ROOT)/third_party/tee_opus/tee_opus.c \
                $(DMX) $(DMXH) $(HDRS) $(TPLIBS)
	@mkdir -p $(B)
	@$(CC) $(CFLAGS) -o $@ test_adec.c media.c plat_stub.c plat_files.c $(AUD)/adec.c \
	        $(ROOT)/third_party/tee_opus/tee_opus.c $(DMX) $(LIBS)

$(B)/test_resample: test_resample.c plat_stub.c $(AUD)/resample.c $(HDRS)
	@mkdir -p $(B)
	@$(CC) $(CFLAGS) -o $@ test_resample.c plat_stub.c $(AUD)/resample.c -lm

STREAM_SRC := $(AUD)/astream.c $(AUD)/resample.c $(AUD)/mixer.c plat_stub.c

$(B)/test_astream: test_astream.c dev_stub.c test_sounds.c $(STREAM_SRC) $(HDRS)
	@mkdir -p $(B)
	@$(CC) $(CFLAGS) -o $@ test_astream.c dev_stub.c test_sounds.c $(STREAM_SRC) -lm -lpthread

$(B)/test_mixer: test_mixer.c dev_stub.c test_sounds.c $(STREAM_SRC) $(HDRS)
	@mkdir -p $(B)
	@$(CC) $(CFLAGS) -o $@ test_mixer.c dev_stub.c test_sounds.c $(STREAM_SRC) -lm -lpthread

# the same mixer test on leaf 1.1's generated sounds, once they are there
$(B)/test_mixer_assets: test_mixer.c dev_stub.c test_sounds.c $(STREAM_SRC) $(HDRS) $(ASSETS)
	@mkdir -p $(B)
	@$(CC) $(CFLAGS) -DTEST_SOUNDS_ONLY_HELPERS -DREAL_ASSETS -o $@ test_mixer.c dev_stub.c test_sounds.c \
	        $(STREAM_SRC) $(ASSETS) -lm -lpthread

$(B)/test_macdev: test_macdev.c test_sounds.c $(STREAM_SRC) $(ROOT)/src/plat/mac/audio_out.c $(HDRS)
	@mkdir -p $(B)
	@$(CC) $(CFLAGS) -o $@ test_macdev.c test_sounds.c $(STREAM_SRC) $(ROOT)/src/plat/mac/audio_out.c -lm -lpthread

# the RPCS3 test's helpers: the embedded packets (ps3_build.sh) and the comparison of the PPU's decode (rpcs3_audio.sh)
$(B)/embed_media: embed_media.c media.c ppu_set.h media.h
	@mkdir -p $(B)
	@$(CC) $(CFLAGS) -o $@ embed_media.c media.c

$(B)/ppu_compare: ppu_compare.c media.c plat_stub.c plat_files.c $(AUD)/adec.c $(ROOT)/third_party/tee_opus/tee_opus.c \
                  ppu_set.h ppu_play.h $(DMX) $(DMXH) $(HDRS) $(TPLIBS)
	@mkdir -p $(B)
	@$(CC) $(CFLAGS) -o $@ ppu_compare.c media.c plat_stub.c plat_files.c $(AUD)/adec.c \
	        $(ROOT)/third_party/tee_opus/tee_opus.c $(DMX) $(LIBS)

# (mkmedia.sh first: when it makes its media again it clears the folder's sound files, mkaudio.sh's too)
adec: $(B)/test_adec
	@sh mkmedia.sh > $(B)/mkmedia.txt 2>&1 || { tail -5 $(B)/mkmedia.txt; echo "ADEC FAILED (mkmedia.sh)"; exit 1; }
	@sh $(ROOT)/tools/media/mkaudio.sh > $(B)/mkaudio.txt 2>&1 || { tail -5 $(B)/mkaudio.txt; echo "ADEC FAILED (mkaudio.sh)"; exit 1; }
	@$(B)/test_adec "$$(sh mkmedia.sh)"

resample: $(B)/test_resample
	@$(B)/test_resample

astream: $(B)/test_astream
	@$(B)/test_astream

mixer: $(B)/test_mixer $(B)/test_macdev $(if $(ASSETS),$(B)/test_mixer_assets)
	@$(B)/test_mixer > $(B)/mixer.txt; r=$$?; cat $(B)/mixer.txt; \
	 $(if $(ASSETS),$(B)/test_mixer_assets > $(B)/mixer_assets.txt; a=$$?; cat $(B)/mixer_assets.txt;,a=0; echo "(no player/assets/gen/mp_sounds.c yet: the synthetic sounds only)";) \
	 $(B)/test_macdev "$(B)/macdev.wav" > $(B)/macdev.txt; m=$$?; cat $(B)/macdev.txt; \
	 if [ $$r -eq 0 ] && [ $$a -eq 0 ] && [ $$m -eq 0 ]; then echo "MIXER OK"; else echo "MIXER FAILED"; exit 1; fi
