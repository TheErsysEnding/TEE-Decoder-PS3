# player/tests/ui/Makefile - the gates of leaf 1.7 (the UI), on the Mac simulator:
#   make -s -C player/tests/ui shots    G1: a screenshot of every screen and state at 1920 x 1080 and 1280 x 720,
#                                           each checked (not blank, the screen the log names, the focus visible,
#                                           720p like 1080p)                                    -> UI SHOTS OK
#   make -s -C player/tests/ui nav      G2: navigation reaches every screen and comes back with BACK; every action's
#                                           sound is in what the simulator played; the settings survive a restart
#                                                                                                -> UI NAV OK
#   make -s -C player/tests/ui perf     G3: the draw list's build time (median of >= 600 frames a screen) and its
#                                           quads                                                -> UI PERF OK
#   sh player/tests/ui/build_all.sh     G4: the PS3 app and the simulator build without a warning -> UI BUILD OK
#
# The simulator of these runs is the player's own (player/mac/Makefile) with the UI's test doubles of mp_player.h
# (fake_player.c) and mp_library.h (fake_library.c, V0.0.2) in place of src/playback and src/library - also once the
# real ones are there, so that the screenshots stay the same; the fixture's volumes and library are made from the test
# media (mkfixture.sh). Everything goes to build/.
.SUFFIXES:
.PHONY: all sim perf_bin asan_bin fixture tools shots nav perf asan clean

ROOT     := $(abspath $(CURDIR)/../../..)
PLAYER   := $(ROOT)/player
B        := $(CURDIR)/build
# the player's sources as player/mac/Makefile takes them, without the playback engine, with the test double
SIM_DIRS := core render demux audio image ui app plat/mac
SIM_SRCS := $(filter-out %_ps3.c,$(foreach d,$(SIM_DIRS),$(wildcard $(PLAYER)/src/$(d)/*.c))) \
            $(wildcard $(PLAYER)/assets/gen/*.c) $(CURDIR)/fake_player.c $(CURDIR)/fake_library.c
PERF_SRCS := $(filter-out $(PLAYER)/src/plat/mac/main.c,$(SIM_SRCS)) $(CURDIR)/perf_ui.c

all: shots nav perf

# the gates may run at once (gate-check): what they share - the simulator's build, the fixture - is made under a lock
# (a folder; removed however the shell ends)
LOCKED = mkdir -p $(B); until mkdir $(B)/.lock-$(1) 2>/dev/null; do sleep 1; done; trap 'rmdir $(B)/.lock-$(1)' EXIT INT TERM;

sim:
	@$(call LOCKED,sim) $(MAKE) --no-print-directory -C $(PLAYER)/mac -j8 BUILD=../tests/ui/build/sim 'PLAYER_SRCS=$(SIM_SRCS)' \
	  > $(B)/sim-build.log 2>&1 || { tail -30 $(B)/sim-build.log; echo "UI: the simulator did not build"; exit 1; }

perf_bin:
	@mkdir -p $(B)
	@$(MAKE) --no-print-directory -C $(PLAYER)/mac -j8 BUILD=../tests/ui/build/perf TARGET=perf_ui \
	  'PLAYER_SRCS=$(PERF_SRCS)' EXTRA_CFLAGS=-I$(PLAYER)/src/ui \
	  > $(B)/perf-build.log 2>&1 || { tail -30 $(B)/perf-build.log; echo "UI: perf_ui did not build"; exit 1; }

# (not a gate: the scripts' sessions once more with AddressSanitizer and UndefinedBehaviorSanitizer)
asan_bin:
	@mkdir -p $(B)
	@$(MAKE) --no-print-directory -C $(PLAYER)/mac -j8 BUILD=../tests/ui/build/asan 'PLAYER_SRCS=$(SIM_SRCS)' \
	  'EXTRA_CFLAGS=-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined' \
	  'EXTRA_LIBS=-fsanitize=address,undefined' > $(B)/asan-build.log 2>&1 || { tail -30 $(B)/asan-build.log; exit 1; }

# (V0.0.2: with the fixture's library - shots2 with its late files -, the gallery and the music player's scripts too)
asan: asan_bin fixture
	@for s in shots shots2 shots3 nav1 perf; do \
	  MP_SIM_SCRIPT=$(CURDIR)/scripts/$$s.txt MP_SIM_SHOT_DIR=$(B)/asan-run/$$s MP_SIM_DATA=$(B)/asan-run/data-$$s \
	  MP_SIM_VOLUMES="$(B)/fixture/usb1=USB 1:usb;$(B)/fixture/hdd=:hdd" FAKE_PLAYER_FAIL=Konzert:1200 \
	  MP_SIM_LIBRARY=/dev_hdd0/TEE_mediaplayer FAKE_LIBRARY_INFO=$(B)/fixture/info.tsv \
	  FAKE_LIBRARY_LATE="$$(if [ $$s = shots2 ]; then cat $(B)/fixture/late.txt; fi)" \
	  ASAN_OPTIONS=detect_leaks=0 $(B)/asan/mp_sim > $(B)/asan-$$s.log 2>&1 || { tail -20 $(B)/asan-$$s.log; echo "UI ASAN FAILED: $$s"; exit 1; }; \
	  if grep -q 'AddressSanitizer\|runtime error' $(B)/asan-$$s.log; then grep -m5 'AddressSanitizer\|runtime error' $(B)/asan-$$s.log; echo "UI ASAN FAILED: $$s"; exit 1; fi; \
	done; echo "UI ASAN OK (shots, shots2, shots3, nav1, perf: no finding)"

$(B)/fixture/.stamp: $(CURDIR)/mkfixture.sh
	@$(call LOCKED,fixture) if [ ! -f $@ ] || [ $< -nt $@ ]; then sh $(CURDIR)/mkfixture.sh $(B)/fixture > /dev/null && touch $@; fi

fixture: $(B)/fixture/.stamp

$(B)/dump_sounds: $(CURDIR)/dump_sounds.c $(PLAYER)/assets/gen/mp_sounds.c
	@mkdir -p $(B)
	@clang -std=gnu99 -O1 -Wall -Wextra -Werror -I$(PLAYER)/src/core -o $@.tmp $^ && mv $@.tmp $@

tools: $(B)/dump_sounds

shots: sim fixture
	@node $(CURDIR)/shots.mjs

nav: sim fixture tools
	@node $(CURDIR)/nav.mjs

perf: perf_bin fixture
	@node $(CURDIR)/perf.mjs

clean:
	@rm -rf $(B)
