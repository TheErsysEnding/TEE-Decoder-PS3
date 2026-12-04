# TEE VP9 SPU Test, the Mac side:
#   vp9parse   the parse stage alone over streams (headers, tiles, records, adaptation)
#   vp9dec     the whole decoder (parse -> records -> pixels), every picture against the ffmpeg/libvpx MD5s
CC      = clang
CFLAGS  = -O2 -g -Wall -Wextra -std=gnu99 -I../common
COMMON  = ../common/vp9_dec.h ../common/vp9_tables.h ../common/vp9_refdsp.h ../common/vp9_recon.h

all: vp9parse vp9dec

vp9_tables.o: ../common/vp9_tables.c $(COMMON)
	$(CC) $(CFLAGS) -c $< -o $@
vp9_parse.o: ../common/vp9_parse.c ../common/vp9_ref_contexts.h $(COMMON)
	$(CC) $(CFLAGS) -c $< -o $@
vp9parse: vp9parse.c vp9_ivf.h vp9_parse.o vp9_tables.o
	$(CC) $(CFLAGS) -o $@ vp9parse.c vp9_parse.o vp9_tables.o

vp9_refdsp.o: ../common/vp9_refdsp.c $(COMMON)
	$(CC) $(CFLAGS) -Wno-unused-parameter -Wno-sign-compare -c $< -o $@
vp9_recon.o: ../common/vp9_recon.c $(COMMON)
	$(CC) $(CFLAGS) -c $< -o $@
vp9dec: vp9dec.c vp9_ivf.h md5.h vp9_parse.o vp9_recon.o vp9_refdsp.o vp9_tables.o
	$(CC) $(CFLAGS) -o $@ vp9dec.c vp9_parse.o vp9_recon.o vp9_refdsp.o vp9_tables.o

clean:
	rm -f *.o vp9parse vp9dec spu_sim spu_pixel_sim test_chroma_plan

# the SPU program on the Mac, with stand-ins for the SPU headers (mac/spu_stub)
spu_sim: spu_sim.c vp9_ivf.h ../ps3/spu/source/main.c ../ps3/source/vp9_job.h ../common/vp9_parse.c ../common/vp9_tables.c $(COMMON) spu_stub/spu_mfcio.h
	$(CC) -O2 -g -Wall -std=gnu99 -Wno-unused-function -Ispu_stub -I../ps3/source -I../common -o $@ spu_sim.c

# Explicit dependencies prevent silently using an old pixel-simulator binary.
spu_pixel_sim: spu_pixel_sim.c vp9_ivf.h md5.h ../ps3/spu_pixel/source/main.c ../ps3/source/vp9_pix_job.h ../common/vp9_parse.c ../common/vp9_tables.c ../common/vp9_refdsp.c ../common/vp9_rsxmc.c ../common/vp9_rsxmc.h $(COMMON) $(wildcard spu_stub/*.h spu_stub/sys/*.h)
	$(CC) $(CFLAGS) -Wno-unused-function -Wno-unused-parameter -Wno-sign-compare -Ispu_stub -I../ps3/source -o $@ spu_pixel_sim.c ../common/vp9_parse.c ../common/vp9_rsxmc.c

# Differential planner test; override CFLAGS to enable ASan/UBSan.
test_chroma_plan: test_chroma_plan.c test_chroma_plan_baseline.h ../ps3/spu_pixel/source/main.c ../ps3/source/vp9_pix_job.h ../common/vp9_tables.c ../common/vp9_refdsp.c $(COMMON) $(wildcard spu_stub/*.h spu_stub/sys/*.h)
	$(CC) $(CFLAGS) -Wno-unused-function -Wno-unused-parameter -Wno-sign-compare -Ispu_stub -I../ps3/source -o $@ test_chroma_plan.c
