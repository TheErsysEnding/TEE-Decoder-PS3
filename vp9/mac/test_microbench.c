/* Functional/checksum test only. No Mac performance numbers are used. */
#include <assert.h>
#include <stdio.h>
#include "../common/vp9_tables.c"
#include "../common/vp9_parse.c"
static uint32_t fake_clock=0xffffffffu;
#define VP9_BENCH_NOW() (--fake_clock)
#include "../common/vp9_microbench.h"
/* Independent scalar arithmetic-reader reference: bytewise refill, loop
   normalization, ordinary branch; compares the production branchless kernels. */
static uint32_t scalar_bits(const uint8_t *src,const uint8_t *trace,int half)
{
 uint32_t value=0,range=255,pos=0,sum=0;int count=-8;
 for(unsigned i=0;i<VP9_BENCH_OPS;i++) {
  if(!(i&255)){value=0;range=255;pos=0;count=-8;}
  if(count<0) {
   int shift=16-count;
   while(shift>=0){assert(pos<4096);value|=(uint32_t)src[pos++]<<shift;shift-=8;count+=8;}
  }
  unsigned prob=half?128:1+trace[i&255]%255;
  uint32_t split=1+((range-1)*prob>>8),threshold=split<<24;
  if(value>=threshold){sum++;value-=threshold;range-=split;}else range=split;
  while(range<128){range<<=1;value<<=1;count--;}
 }
 return sum^value^range^(uint32_t)count^pos;
}
int main(void)
{
 vp9_parser *p=calloc(1,sizeof(*p));uint8_t src[4096],scratch[2304];
 vp9_bench_result a,b;assert(p);
 bench_run(p,src,scratch,0,&a);
 assert(a.checksum[1]==scalar_bits(src,scratch,0));
 assert(a.checksum[2]==scalar_bits(src,scratch,1));
 uint32_t trace_sum=0;for(unsigned i=0;i<256;i++)trace_sum+=scratch[i];
 assert(a.checksum[0]==trace_sum*(VP9_BENCH_OPS/256));
 uint32_t counts[6][6][4]={0},eob[6][6]={0},counter_hash=0;
 for(unsigned i=0;i<256;i++) {
  unsigned v=scratch[i],band=(v>>2)%6,ctx=v%6,token=v&3;
  counts[band][ctx][token]+=VP9_BENCH_OPS/256;eob[band][ctx]+=VP9_BENCH_OPS/256;
 }
 for(unsigned band=0;band<6;band++)for(unsigned ctx=0;ctx<6;ctx++) {
  for(unsigned token=0;token<4;token++)counter_hash=counter_hash*33u+counts[band][ctx][token];
  counter_hash=counter_hash*33u+eob[band][ctx];
 }
 assert(a.checksum[7]==counter_hash);
 for(unsigned rotation=0;rotation<8;rotation++) {
  memset(p,0xa5,sizeof(*p));memset(scratch,0xa5,sizeof(scratch));
  bench_run(p,src,scratch,rotation,&b);
  assert(a.operations==VP9_BENCH_OPS && b.seed==VP9_BENCH_SEED);
  for(unsigned k=0;k<8;k++)assert(a.checksum[k]==b.checksum[k] && b.ticks[k]==1);
 }
 puts("/* Native functional reference; no performance measurements. */");
 puts("static const uint32_t vp9_bench_expected[VP9_BENCH_CASES] = {");
 for(unsigned k=0;k<8;k++)printf(" 0x%08xu,%s",a.checksum[k],k==7?"\n":"");
 puts("};");free(p);return 0;
}
