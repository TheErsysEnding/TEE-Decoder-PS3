# Mac side of the TEE Decoder:
#   pixel_tool    parser + reconstruction (plain C), every picture compared with ffmpeg; writes the references
#   stream_stats  per-picture slice data and record sizes (ring sizing)
#   tdec_sim      the building block (tee_decoder.c) and the PS3's decoder core with simulated SPEs (forked
#                 processes, the real pixel SPU program), fed and read the way an app does
CC      = clang
CFLAGS  = -O2 -Wall -Wextra -std=gnu99 -I../common
COMMON  = ../common/cabac_slice.h ../common/cabac_tables.h ../common/h264_hdr.h ../common/recon.h \
          ../common/recon_kernels.h ../common/recon_tables.h ../common/dpb.h ../common/pichash.h
PS3SRC  = ../ps3/source
SIMFLAGS = -O2 -Wall -Wno-array-bounds -std=gnu99 -Ispu_stub -I$(PS3SRC) -I../common

all: pixel_tool stream_stats tdec_sim spu_cabac_sim spu_cabac_sim_v0

cabac_fast.o: ../common/cabac_slice.c $(COMMON)
	$(CC) $(CFLAGS) -c $< -o $@
%.o: ../common/%.c $(COMMON)
	$(CC) $(CFLAGS) -c $< -o $@

pixel_tool: pixel_tool.c cabac_fast.o h264_hdr.o recon.o dpb.o
	$(CC) $(CFLAGS) -o $@ $^

stream_stats: stream_stats.c cabac_fast.o h264_hdr.o
	$(CC) $(CFLAGS) -o $@ $^

decoder.o: $(PS3SRC)/decoder.c $(PS3SRC)/decoder.h $(PS3SRC)/plat.h $(PS3SRC)/pixel_job.h $(PS3SRC)/cabac_job.h $(COMMON)
	$(CC) $(CFLAGS) -I$(PS3SRC) -c $< -o $@
plat_sim.o: plat_sim.c $(PS3SRC)/plat.h $(PS3SRC)/pixel_job.h $(PS3SRC)/cabac_job.h
	$(CC) $(CFLAGS) -I$(PS3SRC) -c $< -o $@
spu_pixel_mac.o: spu_pixel_mac.c ../ps3/spu_pixel/source/main.c ../common/recon.c spu_stub/spu_mfcio.h $(COMMON)
	$(CC) $(SIMFLAGS) -c $< -o $@
tee_decoder.o: $(PS3SRC)/tee_decoder.c $(PS3SRC)/tee_decoder.h $(PS3SRC)/decoder.h $(PS3SRC)/plat.h $(COMMON)
	$(CC) $(CFLAGS) -I$(PS3SRC) -c $< -o $@
tdec_sim: tdec_sim.c tee_decoder.o decoder.o plat_sim.o spu_pixel_mac.o cabac_fast.o h264_hdr.o dpb.o
	$(CC) $(CFLAGS) -I$(PS3SRC) -o $@ $^ -lpthread

# the building block as an app gets it (../baustein/source/tee_decoder, made by tools/make_baustein.sh): the same
# test, every one of the block's own symbols renamed by its td_names.h (the test's and plat_sim's calls included)
BS       = ../baustein/source/tee_decoder
BSRC     = $(BS)/tee_decoder.c $(BS)/td_core.c $(BS)/td_dpb.c $(BS)/td_h264_hdr.c
tdec_sim_baustein: tdec_sim.c plat_sim.c $(BSRC) $(BS)/td_names.h spu_pixel_mac.o cabac_fast.o
	$(CC) $(CFLAGS) -I$(PS3SRC) -include $(BS)/td_names.h -o $@ tdec_sim.c plat_sim.c $(BSRC) spu_pixel_mac.o cabac_fast.o -lpthread

# the CABAC SPU program on the Mac (stand-in intrinsics and DMA): the tuned parser and the frozen one
CABACSPU = ../ps3/spu_cabac/source/main.c ../ps3/spu_cabac/v0/cabac_slice_v0.c ../common/cabac_slice.c \
           $(PS3SRC)/cabac_job.h spu_stub_cabac/spu_intrinsics.h spu_stub_cabac/spu_mfcio.h $(COMMON)
spu_cabac_sim: spu_cabac_sim.c h264_hdr.o $(CABACSPU)
	$(CC) -O2 -Wall -std=gnu99 -D__SPU__ -Ispu_stub_cabac -I$(PS3SRC) -I../common -o $@ spu_cabac_sim.c h264_hdr.o
spu_cabac_sim_v0: spu_cabac_sim.c h264_hdr.o $(CABACSPU)
	$(CC) -O2 -Wall -std=gnu99 -D__SPU__ -DCABAC_V0 -Ispu_stub_cabac -I$(PS3SRC) -I../common -o $@ spu_cabac_sim.c h264_hdr.o

clean:
	rm -f *.o pixel_tool stream_stats tdec_sim spu_cabac_sim spu_cabac_sim_v0

.PHONY: all clean
