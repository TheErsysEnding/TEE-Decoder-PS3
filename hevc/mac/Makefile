# TEE HEVC - Mac reference model. Every module is one leaf of the plan; the check-* targets compile a leaf's
# sources alone (warnings are errors), the test_* targets are the leaves' own unit tests, hevcdec is the whole
# decoder (modules not written yet are replaced by the weak stand-ins of stubs.c), hevcdec-full the decoder without
# any stand-in.
CC      = clang
CFLAGS  = -std=gnu99 -O2 -g -Wall -Wextra -Werror -I../common
C       = ../common

PPU     = $(C)/hevc_bits.c $(C)/hevc_ps.c $(C)/hevc_sh.c $(C)/hevc_sei.c $(C)/hevc_dpb.c $(C)/hevc_dec.c $(C)/md5.c
PARSER  = $(C)/hevc_cabac.c $(C)/hevc_ctu.c
MOTION  = $(C)/hevc_mv.c
RECON   = $(C)/hevc_recon.c $(C)/hevc_intra.c $(C)/hevc_tr.c
INTER   = $(C)/hevc_inter.c
FILTERS = $(C)/hevc_bs.c $(C)/hevc_dbk.c $(C)/hevc_sao.c
SHARED  = $(C)/hevc_avail.c
ALL     = $(PPU) $(PARSER) $(MOTION) $(RECON) $(INTER) $(FILTERS) $(SHARED)
HDRS    = $(wildcard $(C)/*.h)

.PHONY: check-ppu check-parser check-motion check-recon check-inter check-filters check-shared clean

check-ppu:
	@for f in $(PPU) hevcdec.c; do $(CC) $(CFLAGS) -fsyntax-only $$f || exit 1; done; echo "CHECK-PPU OK"
check-parser:
	@for f in $(PARSER) test_cabac.c; do $(CC) $(CFLAGS) -fsyntax-only $$f || exit 1; done; echo "CHECK-PARSER OK"
check-motion:
	@for f in $(MOTION) test_mv.c; do $(CC) $(CFLAGS) -fsyntax-only $$f || exit 1; done; echo "CHECK-MOTION OK"
check-recon:
	@for f in $(RECON) test_recon.c; do $(CC) $(CFLAGS) -fsyntax-only $$f || exit 1; done; echo "CHECK-RECON OK"
check-inter:
	@for f in $(INTER) test_inter.c; do $(CC) $(CFLAGS) -fsyntax-only $$f || exit 1; done; echo "CHECK-INTER OK"
check-filters:
	@for f in $(FILTERS) test_filters.c; do $(CC) $(CFLAGS) -fsyntax-only $$f || exit 1; done; echo "CHECK-FILTERS OK"
check-shared:
	@for f in $(SHARED) stubs.c; do $(CC) $(CFLAGS) -fsyntax-only $$f || exit 1; done; echo "CHECK-SHARED OK"

# unit tests of the leaves
test_cabac: test_cabac.c $(C)/hevc_cabac.c $(SHARED) $(HDRS)
	$(CC) $(CFLAGS) -o $@ test_cabac.c $(C)/hevc_cabac.c $(SHARED)
test_mv: test_mv.c $(MOTION) $(SHARED) $(HDRS)
	$(CC) $(CFLAGS) -o $@ test_mv.c $(MOTION) $(SHARED)
test_recon: test_recon.c $(C)/hevc_intra.c $(C)/hevc_tr.c $(SHARED) $(HDRS)
	$(CC) $(CFLAGS) -o $@ test_recon.c $(C)/hevc_intra.c $(C)/hevc_tr.c $(SHARED)
test_inter: test_inter.c $(INTER) $(SHARED) $(HDRS)
	$(CC) $(CFLAGS) -o $@ test_inter.c $(INTER) $(SHARED)
test_filters: test_filters.c $(FILTERS) $(SHARED) $(HDRS)
	$(CC) $(CFLAGS) -o $@ test_filters.c $(FILTERS) $(SHARED)

# the decoder: modules that do not exist yet come from the weak stand-ins in stubs.c
hevcdec: hevcdec.c stubs.c $(wildcard $(ALL)) $(HDRS)
	$(CC) $(CFLAGS) -o $@ hevcdec.c stubs.c $(wildcard $(ALL))
hevcdec-full: hevcdec.c $(ALL) $(HDRS)
	$(CC) $(CFLAGS) -o $@ hevcdec.c $(ALL)

clean:
	rm -rf hevcdec hevcdec-full test_cabac test_mv test_recon test_inter test_filters *.dSYM
