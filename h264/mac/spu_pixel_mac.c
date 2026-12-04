/* The pixel SPU program (ps3/spu_pixel/source/main.c) built for the Mac simulation: plain C kernels, the
   stand-in headers of spu_stub/, its main() renamed so that plat_sim.c can run it in a forked process. */
#define main spu_pixel_main
#include "../ps3/spu_pixel/source/main.c"
