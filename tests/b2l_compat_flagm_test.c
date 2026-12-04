#include "b2l_compat.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static int ok(uint64_t a, void *o){(void)a;(void)o;return 0;}
static uint32_t run(uint32_t i, uint32_t cpsr, uint64_t x1){
  struct b2l_compat_ctx c; memset(&c,0,sizeof c); c.pc=0x1000; c.cpsr=cpsr; c.x[1]=x1;
  struct b2l_compat_ops o; memset(&o,0,sizeof o); o.mode=B2L_COMPAT_MODE_STRIPPED; o.validate_pc=ok;
  assert(b2l_compat_emulate_reference(i,&c,&o)==B2L_COMPAT_OK); assert(c.pc==0x1004); return c.cpsr;}
#define N (1u<<31)
#define Z (1u<<30)
#define C (1u<<29)
#define V (1u<<28)
int main(void){
  assert(run(0xd500401f,0,0)==C);                 /* CFINV */
  assert(run(0xd500405f,N|C|V,0)==Z);             /* AXFLAG: Z=Z|V, C=C&!V */
  assert(run(0xd500403f,0,0)==N);                 /* XAFLAG: N=!C&!Z */
  assert(run(0xd500403f,Z,0)==(C|V));                 /* XAFLAG: V=!C&Z, C=C|Z -> C too */
  assert(run(0x3a00082d,C,0x80)==(N|C|V));        /* SETF8 W1: x=0x80 -> N, V=x8^x7, C kept */
  assert(run(0x3a00482d,0,0x10000)==(Z|V));       /* SETF16 W1: low16=0 -> Z, V=x16^x15 */
  assert(run(0xba00042f,0,0xf)==(N|Z|C|V));       /* RMIF X1,#0,#15 */
  assert(run(0xba00842a,N|Z|C|V,0x0)==(Z|V));     /* RMIF X1,#1,#10: N,C from t=0, Z,V kept */
  puts("flagm ok"); return 0;}
