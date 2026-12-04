# player/tests/playback/Makefile - the gates of leaf 1.6 (playback):
#   make -s -C player/tests/playback check       G1: every test medium through the engine on the Mac simulator
#                                                    (run_g1.sh)                                -> PLAYBACK MAC OK
#   make -s -C player/tests/playback vdec_hevc   G2: the first 60 pictures of every HEVC test medium through the HEVC
#                                                    adapter equal ffmpeg's framemd5 (run_g2.sh) -> VDEC HEVC MAC OK
#   sh player/tests/playback/ps3_build.sh        G3: the engine and both adapters build with PSL1GHT
#   sh player/tests/playback/rpcs3_play.sh       G4: a PS3 test program plays a VP9 and an HEVC file in RPCS3
#   make -s -C player/tests/playback bins        only the Mac test programs (build/mac/play_test, vdec_test)
# The test programs are built by the simulator's own Makefile (player/mac/Makefile: the HEVC block with its Mac
# platform and its SPE workers beside the program) from the platform, the containers, the sound, the playback engine
# and the test's own file. Everything goes to build/ (ignored by git); the references to build/refs (refs.sh).
.SUFFIXES:
.PHONY: check vdec_hevc bins clean

ROOT     := $(abspath $(CURDIR)/../../..)
PLAYER   := $(ROOT)/player
B        := $(CURDIR)/build
ENGINE   := $(PLAYER)/src/plat/mac/plat_mac.c $(PLAYER)/src/plat/mac/audio_out.c \
            $(wildcard $(PLAYER)/src/demux/*.c) $(wildcard $(PLAYER)/src/audio/*.c) \
            $(filter-out %_ps3.c,$(wildcard $(PLAYER)/src/playback/*.c)) $(PLAYER)/assets/gen/mp_sounds.c

check:
	@sh ./run_g1.sh

vdec_hevc:
	@sh ./run_g2.sh

bins:
	@mkdir -p $(B)
	@$(MAKE) --no-print-directory -C $(PLAYER)/mac -j8 BUILD=../tests/playback/build/mac TARGET=play_test \
	  'PLAYER_SRCS=$(ENGINE)' EXTRA_SRCS=$(CURDIR)/play_test.c > $(B)/play_test-build.log 2>&1 || \
	  { tail -30 $(B)/play_test-build.log; echo "playback: play_test did not build"; exit 1; }
	@$(MAKE) --no-print-directory -C $(PLAYER)/mac -j8 BUILD=../tests/playback/build/mac TARGET=vdec_test \
	  'PLAYER_SRCS=$(ENGINE)' EXTRA_SRCS=$(CURDIR)/vdec_test.c > $(B)/vdec_test-build.log 2>&1 || \
	  { tail -30 $(B)/vdec_test-build.log; echo "playback: vdec_test did not build"; exit 1; }

clean:
	@rm -rf $(B)
