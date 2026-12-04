# player/tests/library/Makefile - the gates of leaf 2.1 (the media library, src/library):
#   make -s -C player/tests/library check        G1: the library on the Mac against trees changed while it runs,
#                                                    also under ThreadSanitizer and leaks (run_check.sh) -> LIBRARY MAC OK
#   sh player/tests/library/ps3_build.sh         G2: the library with PSL1GHT, and in the app      -> LIBRARY PS3 BUILD OK
#   sh player/tests/library/rpcs3_library.sh     G3: a PS3 test program runs the library in RPCS3 -> LIBRARY RPCS3 OK
#   make -s -C player/tests/library bins         only the Mac test programs: build/lib_test, build/lib_test_tsan
#   make -s -C player/tests/library plant PLANT=<dir> OUT=<file> [PLANT_FLAGS=...]   lib_test from the library's
#                                                    sources in <dir> (the planted faults of run_check.sh)
# The test programs are the platform (src/plat/mac/plat_mac.c), the demuxer (src/demux), the picture module
# (src/image, leaf 2.7: the library looks at pictures' headers through it), the library and lib_test.c, built with the
# simulator's flags (player/mac/Makefile: -std=gnu99 -O2 -g -ffp-contract=off -Wall -Wextra -Werror).
# DEMUX_EXCLUDE (patterns) leaves demuxer files out - for a moment when another part's file does not build; the gates
# take every one. Everything goes to build/ (ignored by git); the trees to ~/Library/Caches/tee-player-libtest.
.SUFFIXES:
.PHONY: check bins plant clean

ROOT     := $(abspath $(CURDIR)/../../..)
P        := $(ROOT)/player
B        := $(CURDIR)/build
DEMUX_EXCLUDE ?=
DEMUX    := $(filter-out $(DEMUX_EXCLUDE),$(wildcard $(P)/src/demux/*.c))
LIBSRC   := $(wildcard $(P)/src/library/*.c)
IMAGE    := $(filter-out %_ps3.c,$(wildcard $(P)/src/image/*.c))
BASE     := $(P)/src/plat/mac/plat_mac.c $(DEMUX) $(IMAGE) $(CURDIR)/lib_test.c
HEADERS  := $(wildcard $(P)/src/core/*.h $(P)/src/plat/mac/*.h $(P)/src/demux/*.h $(P)/src/library/*.h $(P)/src/image/*.h)
INC      := -I$(P)/src/core -I$(P)/src/plat/mac -I$(P)/src/demux -I$(P)/src/library -I$(P)/src/image \
            -I$(P)/third_party/build/mac/include
CFLAGS   := -std=gnu99 -O2 -g -ffp-contract=off -Wall -Wextra -Werror -DMP_PLAT_MAC=1 $(INC)
TSAN     := -O1 -fno-omit-frame-pointer -fsanitize=thread
LIBS     := -lm -lpthread

check:
	@sh ./run_check.sh

bins: $(B)/lib_test $(B)/lib_test_tsan

$(B)/lib_test: $(BASE) $(LIBSRC) $(HEADERS)
	@mkdir -p $(B)
	@clang $(CFLAGS) $(BASE) $(LIBSRC) -o $@ $(LIBS)

$(B)/lib_test_tsan: $(BASE) $(LIBSRC) $(HEADERS)
	@mkdir -p $(B)
	@clang $(CFLAGS) $(TSAN) $(BASE) $(LIBSRC) -o $@ $(LIBS)

plant:
	@test -n "$(PLANT)" && test -n "$(OUT)" || { echo "plant: PLANT=<dir> OUT=<file>"; exit 2; }
	@clang -I$(PLANT) $(CFLAGS) $(PLANT_FLAGS) $(BASE) $(wildcard $(PLANT)/*.c) -o $(OUT) $(LIBS)

clean:
	@rm -rf $(B)
