/* Include after vp9_parse.c, with VP9_BENCH_NOW() defined by the host.
   Synthetic local-store kernels, NOT a decomposition of real video wall time.
   Setup and final checksums are outside each timed interval. Loop/input work
   remains inside; report it, do not blindly subtract it or sum the cases. */
#include "vp9_bench.h"
#define VP9_BENCH_BARRIER() __asm__ volatile("" ::: "memory")
static uint32_t bench_random(uint32_t *state)
{
 uint32_t x=*state; x^=x<<13; x^=x>>17; x^=x<<5; *state=x; return x;
}
static void bench_prepare(vp9_parser *p, uint8_t *src, uint8_t *trace)
{
 uint32_t state=VP9_BENCH_SEED, i;
 uint8_t *probs=(uint8_t *)p->fc.coef_probs;
 for(i=0;i<4096;i++)src[i]=(uint8_t)bench_random(&state);
 src[0]&=127;
 for(i=0;i<256;i++) {
  unsigned v=(uint8_t)bench_random(&state);
  trace[i]=(uint8_t)v;
  trace[256+i]=(uint8_t)(v%6);           /* token energy, prepared outside timing */
  trace[512+i]=(uint8_t)((v>>2)%COEF_BANDS);
  trace[768+i]=(uint8_t)(v%COEFF_CONTEXTS);
  trace[1024+i]=(uint8_t)(v&3);
 }
 for(i=0;i<sizeof(p->fc.coef_probs);i++)probs[i]=(uint8_t)(1+bench_random(&state)%255);
}
static __attribute__((noinline)) void bench_one(vp9_parser *p, const uint8_t *src, uint8_t *scratch,
                                               unsigned kind, vp9_bench_result *result)
{
 const uint8_t *trace=scratch;
 const uint8_t *energy=scratch+256, *band_trace=scratch+512, *ctx_trace=scratch+768, *token_trace=scratch+1024;
 uint8_t *cache=scratch+1280;
 uint32_t i, start, end, sum=0, n=VP9_BENCH_OPS;
 /* Nothing escapes the timed interval across these compiler barriers. */
 if(kind==0) {
  VP9_BENCH_BARRIER();start=VP9_BENCH_NOW();VP9_BENCH_BARRIER();
  for(i=0;i<n;i++)sum+=trace[i&255];
  VP9_BENCH_BARRIER();end=VP9_BENCH_NOW();VP9_BENCH_BARRIER();
 } else if(kind==1 || kind==2) {
  vp9_bool r;
  memset(&r,0,sizeof(r));
#ifndef VP9_SPU
  r.src=src;
#else
  (void)src;
#endif
  VP9_BENCH_BARRIER();start=VP9_BENCH_NOW();VP9_BENCH_BARRIER();
  for(i=0;i<n;i++) {
   /* Bound input use; initialization is part of the reported kernel cost. */
   if((i&255)==0) { r.value=0; r.range=255; r.count=-8; r.pos=0; r.end=4096; }
   sum+=(uint32_t)(kind==1 ? vp9_read(&r,1+(trace[i&255]%255)) : vp9_read_bit(&r));
  }
  VP9_BENCH_BARRIER();end=VP9_BENCH_NOW();VP9_BENCH_BARRIER();
  sum^=r.value^r.range^(uint32_t)r.count^r.pos;
 } else if(kind>=3 && kind<=6) {
  const unsigned tx=kind-3, mask=(16u<<(2*tx))-1;
  const int16_t *scan=scans[tx][DCT_DCT], *nb=neighbors[tx][DCT_DCT];
  const uint8_t *bands=tx==TX_4X4 ? vp9_coefband_trans_4x4 : vp9_coefband_trans_8x8plus;
  memset(cache,0,1024);
  VP9_BENCH_BARRIER();start=VP9_BENCH_NOW();VP9_BENCH_BARRIER();
  for(i=0;i<n;i++) {
   unsigned c=i&mask, next=(c+1)&mask, ctx;
   cache[scan[c]]=energy[i&255];
   ctx=(1+cache[nb[2*next]]+cache[nb[2*next+1]])>>1;
   sum+=ctx+p->fc.coef_probs[tx][0][0][bands[next]][ctx][0];
  }
  VP9_BENCH_BARRIER();end=VP9_BENCH_NOW();VP9_BENCH_BARRIER();
  for(i=0;i<=mask;i++)sum=sum*33u+cache[i];
 } else {
  uint32_t (*counts)[COEFF_CONTEXTS][UNCONSTRAINED_NODES+1]=p->counts.coef[0][0][0];
  uint32_t (*eob)[COEFF_CONTEXTS]=p->counts.eob_branch[0][0][0];
  memset(&p->counts,0,sizeof(p->counts));
  VP9_BENCH_BARRIER();start=VP9_BENCH_NOW();VP9_BENCH_BARRIER();
  for(i=0;i<n;i++) {
   unsigned at=i&255, band=band_trace[at], ctx=ctx_trace[at], token=token_trace[at];
   counts[band][ctx][token]++; eob[band][ctx]++;
  }
  VP9_BENCH_BARRIER();end=VP9_BENCH_NOW();VP9_BENCH_BARRIER();
  for(unsigned band=0;band<COEF_BANDS;band++)for(unsigned ctx=0;ctx<COEFF_CONTEXTS;ctx++) {
   for(unsigned token=0;token<4;token++)sum=sum*33u+counts[band][ctx][token];
   sum=sum*33u+eob[band][ctx];
  }
 }
 result->ticks[kind]=start-end;
 result->checksum[kind]=sum;
}
static void bench_run(vp9_parser *p, uint8_t *src, uint8_t *scratch, unsigned rotation, vp9_bench_result *result)
{
 memset(result,0,sizeof(*result));
 bench_prepare(p,src,scratch);
 result->operations=VP9_BENCH_OPS; result->seed=VP9_BENCH_SEED;
 for(unsigned k=0;k<VP9_BENCH_CASES;k++)bench_one(p,src,scratch,(k+rotation)%VP9_BENCH_CASES,result);
}
#undef VP9_BENCH_BARRIER
