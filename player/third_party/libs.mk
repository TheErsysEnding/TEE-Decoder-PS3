# libs.mk - compiles libopus 1.5.2 (its decoder) and faad2 2.11.2 for one target into static libraries. Run by
# build_libs.sh, which checks the sources and sets every variable below; not meant to be run alone.
#   OUT         the target's folder (build/mac or build/ppu): obj/, lib/
#   CC, AR      the target's compiler and archiver
#   TFLAGS      the target's code generation flags (optimisation, CPU)
#   OPUS, FAAD  the unpacked sources (in the source cache, never copied into the repository)
#   OPUS_FILES  libopus's .c files relative to OPUS; FAAD_FILES faad2's relative to FAAD/libfaad
# The libraries are third-party code, compiled unchanged at the compiler's default warning level (build_libs.sh
# counts the warnings in its log, tests/audio/ps3_build.sh fails on any - there is none). With -Wall, clang gives none either; ppu-gcc 13 gives four
# -Wmaybe-uninitialized, all false positives of its flow analysis on arrays filled in a loop before use (libopus
# silk/NLSF2A.c cos_LSF_QA twice, faad2 libfaad/ps_dec.c input_re1 / input_re2 in channel_filter12) - checked
# 2026-12-02. Defines: libopus as TEE's Opus block was verified (float, VAR_ARRAYS); faad2 as its own CMake build
# (FAAD_DEFINES) and as TEE-VP9-SPU-TEST's PPU build.

OPUS_DEF := -DOPUS_BUILD -DVAR_ARRAYS -DHAVE_LRINTF=1 -DHAVE_LRINT=1 \
            -I$(OPUS)/include -I$(OPUS)/celt -I$(OPUS)/silk -I$(OPUS)/silk/float -I$(OPUS)
FAAD_DEF := -DHAVE_INTTYPES_H=1 -DHAVE_MEMCPY=1 -DHAVE_STRING_H=1 -DHAVE_STRINGS_H=1 -DHAVE_SYS_STAT_H=1 \
            -DHAVE_SYS_TYPES_H=1 -DPACKAGE_VERSION=\"2.11.2\" -DAPPLY_DRC -DHAVE_LRINTF=1 \
            -I$(FAAD)/include -I$(FAAD)/libfaad

OPUS_O := $(patsubst %.c,$(OUT)/obj/opus/%.o,$(OPUS_FILES))
FAAD_O := $(patsubst %.c,$(OUT)/obj/faad2/%.o,$(FAAD_FILES))

# V0.0.2: the single-file libraries - build_libs.sh writes their implementation units (gen/tp_*.c: tp_config.h, the
# implementation macro, the library) and copies the pinned files into include/
SF_O := $(OUT)/obj/sf/tp_minimp3.o $(OUT)/obj/sf/tp_dr_flac.o $(OUT)/obj/sf/tp_stb_vorbis.o $(OUT)/obj/sf/tp_stb_image.o

all: $(OUT)/lib/libopus.a $(OUT)/lib/libfaad2.a $(OUT)/lib/libminimp3.a $(OUT)/lib/libdrflac.a \
     $(OUT)/lib/libstbvorbis.a $(OUT)/lib/libstbimage.a

$(OUT)/obj/sf/%.o: $(OUT)/gen/%.c $(OUT)/include/tp_config.h
	@mkdir -p $(dir $@)
	@$(CC) $(TFLAGS) -I$(OUT)/include -c $< -o $@

$(OUT)/lib/libminimp3.a: $(OUT)/obj/sf/tp_minimp3.o
	@rm -f $@ && $(AR) rcs $@ $<
$(OUT)/lib/libdrflac.a: $(OUT)/obj/sf/tp_dr_flac.o
	@rm -f $@ && $(AR) rcs $@ $<
$(OUT)/lib/libstbvorbis.a: $(OUT)/obj/sf/tp_stb_vorbis.o
	@rm -f $@ && $(AR) rcs $@ $<
$(OUT)/lib/libstbimage.a: $(OUT)/obj/sf/tp_stb_image.o
	@rm -f $@ && $(AR) rcs $@ $<

$(OUT)/obj/opus/%.o: $(OPUS)/%.c
	@mkdir -p $(dir $@)
	@$(CC) $(TFLAGS) $(OPUS_DEF) -c $< -o $@

$(OUT)/obj/faad2/%.o: $(FAAD)/libfaad/%.c
	@mkdir -p $(dir $@)
	@$(CC) $(TFLAGS) $(FAAD_DEF) -c $< -o $@

$(OUT)/lib/libopus.a: $(OPUS_O)
	@mkdir -p $(dir $@)
	@rm -f $@
	@$(AR) rcs $@ $(OPUS_O)

$(OUT)/lib/libfaad2.a: $(FAAD_O)
	@mkdir -p $(dir $@)
	@rm -f $@
	@$(AR) rcs $@ $(FAAD_O)

.PHONY: all
