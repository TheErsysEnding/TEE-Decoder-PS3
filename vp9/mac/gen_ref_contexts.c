#include <stdio.h>
#include "../common/vp9_parse.c"
#include "../common/vp9_tables.c"
#include "ref_context_oracle.h"
static void neighbor(vp9_nb *n,int index) {
 memset(n,0,sizeof(*n));
 n->ref_frame[0]=(int8_t)((index-1)/5-1);
 n->ref_frame[1]=(int8_t)((index-1)%5-1);
}
int main(void) {
 puts("/* Generated from the 3.12 ctx_single_ref_p1/p2 functions.\n"
      "   Neighbor 0 = absent; otherwise 1 + (ref0+1)*5 + (ref1+1).\n"
      "   Entry: p1 in bits 0..2, p2 in bits 3..5. 26 x 26 = 676 bytes. */");
 puts("static const uint8_t vp9_single_ref_contexts[26 * 26] = {");
 for(int a=0;a<26;a++) {
  printf("\t");
  for(int l=0;l<26;l++) {
   tile_ctx t={0};vp9_nb above,left;
   if(a){neighbor(&above,a);t.above=&above;}
   if(l){neighbor(&left,l);t.left=&left;}
   int x=ctx_single_ref_p1(&t),y=ctx_single_ref_p2(&t);
   if(x<0||x>4||y<0||y>4)return 1;
   printf("0x%02x,",x|(y<<3));
  }
  puts("");
 }
 puts("};");
}
