#include <assert.h>
#include <stdio.h>
#include "../common/vp9_parse.c"
#include "../common/vp9_tables.c"
static uint32_t rng=123456789;
static uint32_t next(void) {rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;return rng;}
static unsigned long tests;
static void compare(vp9_bool a) {
 vp9_bool b=a;int old=vp9_read(&a,128),fast=vp9_read_bit(&b);
 assert(old==fast && a.range==b.range && a.value==b.value && a.count==b.count && a.pos==b.pos);
 tests++;
}
int main(void) {
 uint8_t src[128];for(int i=0;i<128;i++)src[i]=(uint8_t)next();
 for(unsigned r=128;r<=255;r++) for(int count=0;count<24;count++) {
  uint32_t split=((r+1)>>1)<<24;
  uint32_t values[]={0,1,split-1,split,split+1,UINT32_MAX};
  for(int i=0;i<6;i++) {vp9_bool b={.src=src,.range=r,.count=count,.value=values[i],.end=128};compare(b);}
  for(int i=0;i<1024;i++) {vp9_bool b={.src=src,.range=r,.count=count,.value=next(),.end=128};compare(b);}
 }
 /* Refill, short buffers, end padding, and mixed probability decisions. */
 for(int length=1;length<=128;length++) for(int run=0;run<100;run++) {
  vp9_bool a={.src=src},b={.src=src};bool_init(&a,0,length);b=a;
  for(int i=0;i<1024;i++) {
   int prob=(int)(next()%255)+1;
   int x,y;
   if(i%3) {x=vp9_read(&a,128);y=vp9_read_bit(&b);}
   else {x=vp9_read(&a,prob);y=vp9_read(&b,prob);}
   assert(x==y && a.range==b.range && a.value==b.value && a.count==b.count && a.pos==b.pos);tests++;
  }
 }
 printf("PASS: %lu differential decisions, including refill and end padding\n",tests);
}
