/* Compare the complete old/new planners, including descriptors, DMA lists,
   clipped windows and unfinished references. No PS3 access. */
#define main pixel_main
#include "../ps3/spu_pixel/source/main.c"
#undef main
#include <sys/mman.h>
#include "test_chroma_plan_baseline.h"
uint32_t stub_decrementer;
uint64_t stub_dma_bytes_in, stub_dma_bytes_out, stub_dmas;
static uint32_t seed=0x331cafeu;
static uint32_t rnd(void) { seed=seed*1664525u+1013904223u; return seed; }
static struct snapshot {
 mc_plan p[2]; mfc_list_element_t list[2*LIST_HALF]; uint8_t arena[2*ARENA_HALF];
 slow_win slow[24]; int n,ret; uint64_t dma,bytes;
} before;
static void reset_plan(void) {
 memset(plans,0,sizeof(plans)); memset(wlist,0,sizeof(wlist)); memset(warena,0,sizeof(warena));
 memset(slow_q,0,sizeof(slow_q));slow_n=0;
 stub_dma_bytes_in=stub_dma_bytes_out=stub_dmas=0;
}
int main(void) {
 const size_t reserve=6ull<<30;
 void *raw=mmap(NULL,reserve,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,-1,0);
 if(raw==MAP_FAILED)return 2;
 uint8_t *mem=(uint8_t *)(((uintptr_t)raw+(4ull<<30)-1)&~((4ull<<30)-1));
 for(size_t i=0;i<(8u<<20);i++)mem[i]=(uint8_t)rnd();
 job.width=320;job.height=192;job.aw=320;job.ah=192;
 job.stride_y=512;job.stride_c=256;
 for(int k=0;k<3;k++) {
  uint8_t *m=mem+k*(2u<<20);
  job.ref[k].y=(uint64_t)(uintptr_t)(m+PIX_BORDER_Y*512+PIX_BORDER_Y);
  job.ref[k].u=(uint64_t)(uintptr_t)(m+(1u<<20)+PIX_BORDER_C*256+PIX_BORDER_C);
  job.ref[k].v=job.ref[k].u+(1u<<18);
 }
 win_setup();
 unsigned direct=0,clipped=0,waiting=0,rejected=0;
 for(unsigned i=0;i<20000;i++) {
  rec_q b={0}; const int bs=i%BLOCK_SIZES,comp=(i/BLOCK_SIZES)%2;
  const int slot=(i&1),cap=slot?ARENA_HALF:2*ARENA_HALF;
  b.h.u[0]=(uint16_t)(rnd()%24); b.h.u[1]=(uint16_t)(rnd()%40);
  b.h.u[2]=(bs<<8)|VP9_RB_INTER|(comp?VP9_RB_COMPOUND:0);
  b.h.u[3]=(rnd()%4)<<4;
  b.h.u[5]=((LAST_FRAME+rnd()%3)<<8)|(comp?LAST_FRAME+rnd()%3:0);
  for(int r=0;r<2;r++)for(int v=0;v<8;v++)b.mv[r].s[v]=(int16_t)((int)(rnd()%4001)-2000);
  c_mc=(i>>1)&1;
  for(int k=0;k<3;k++) { rlim_y[k]=i%5?PIX_LIM_ALL:64;rlim_c[k]=i%5?PIX_LIM_ALL:32; }
  reset_plan(); int a=plan_block_baseline(&b,32,64,slot,cap);
  if(!(a&512)&&(a&256))plan_slow(warena+slot*ARENA_HALF);
  memcpy(before.p,plans,sizeof(plans));memcpy(before.list,wlist,sizeof(wlist));
  memcpy(before.arena,warena,sizeof(warena));memcpy(before.slow,slow_q,sizeof(slow_q));
  before.n=slow_n;before.ret=a;before.dma=stub_dmas;before.bytes=stub_dma_bytes_in;
  reset_plan();int z=plan_block(&b,32,64,slot,cap);
  if(!(z&512)&&(z&256))plan_slow(warena+slot*ARENA_HALF);
  if(z!=before.ret||slow_n!=before.n||stub_dmas!=before.dma||stub_dma_bytes_in!=before.bytes||
     memcmp(before.p,plans,sizeof(plans))||memcmp(before.list,wlist,sizeof(wlist))||
     memcmp(before.arena,warena,sizeof(warena))||memcmp(before.slow,slow_q,sizeof(slow_q))) {
   fprintf(stderr,"FAIL case %u bs %d comp %d old %d new %d\n",i,bs,comp,a,z);return 1;
  }
  if(!z)rejected++;else if(z&512)waiting++;else if(z&256)clipped++;else direct++;
 }
 printf("PASS 20000 planner cases: direct %u clipped %u waiting %u capacity rejected %u; descriptors, lists, DMA counts and window bytes identical\n",direct,clipped,waiting,rejected);
 munmap(raw,reserve);return 0;
}
