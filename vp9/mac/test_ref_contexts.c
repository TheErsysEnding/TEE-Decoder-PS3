/* clang -O1 -g -fsanitize=address,undefined -I../common test_ref_contexts.c -o test_ref_contexts */
#include <stdio.h>
#include "../common/vp9_parse.c"
#include "../common/vp9_tables.c"
#include "ref_context_oracle.h"
static void neighbor(vp9_nb *n, int index, unsigned fill) {
 memset(n,fill,sizeof(*n));
 n->ref_frame[0]=(int8_t)((index-1)/5-1);
 n->ref_frame[1]=(int8_t)((index-1)%5-1);
}
int main(void) {
 unsigned count=0;
 for(unsigned fill=0;fill<256;fill++) for(int a=0;a<26;a++) for(int l=0;l<26;l++) {
  tile_ctx t={0};vp9_nb above,left;
  if(a){neighbor(&above,a,fill);t.above=&above;}
  if(l){neighbor(&left,l,255-fill);t.left=&left;}
  unsigned expected=(unsigned)ctx_single_ref_p1(&t)|((unsigned)ctx_single_ref_p2(&t)<<3);
  unsigned actual=single_ref_contexts(&t);
  if(actual!=expected){fprintf(stderr,"mismatch a=%d l=%d fill=%u expected=%u actual=%u\n",a,l,fill,expected,actual);return 1;}
  count++;
 }
 printf("PASS: %u neighbor/context cases (676 pairs x 256 unrelated-field fills)\n",count);
 return 0;
}
