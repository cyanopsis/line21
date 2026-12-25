// Tests biphase.c with made-up lines: codes, jitter, both directions, noise.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "../biphase.h"
#include "../cc.h"
#define TS 0.24826
static void make_line(uint32_t code, double start_us, double samp0_us, int one_up, double jit, double bit_len, uint32_t *s){
  memset(s,0,7*4);
  double bitstart[25]; for(int k=0;k<=24;k++) bitstart[k]=start_us+k*bit_len+((double)rand()/RAND_MAX-0.5)*2*jit;
  for(int i=0;i<224;i++){double t=samp0_us+i*TS; int v=0;
    if(t>=bitstart[0]&&t<bitstart[24]){int k=0;while(t>=bitstart[k+1])k++;
      int bit=(code>>(23-k))&1; double middle=(bitstart[k]+bitstart[k+1])/2;
      int first=one_up? !bit: bit; // one_up: 1 = low->high in the middle
      v = t<middle? first : !first;}
    if(v) s[i>>5]|=1u<<(i&31);}
}
int main(){
  uint32_t codes[]={0x88FFFF,0x80EEEE,0xF12345,0xF00001,0x800DDD|(0x23<<12),0x8DC123,0xF0DD12,0x8AE512,0x87FFFF,0x82CFFF,0x800000|0xFFF};
  int error=0,tot=0; srand(1);
  for(int u=0;u<2;u++) for(int k=0;k<11;k++) for(int r=0;r<200;r++){
    uint32_t s[7]; double samp0=5.62+((double)rand()/RAND_MAX-0.5)*1.0; double bl=2.0*(1+((double)rand()/RAND_MAX-0.5)*0.01);
    make_line(codes[k],11.95+((double)rand()/RAND_MAX-0.5)*1.0,samp0,u,0.08,bl,s);
    uint32_t v; int st; tot++;
    if(!biphase_read(s,&v,&st)||v!=codes[k]){error++; if(error<6)printf("error u=%d code %06X -> %06X\n",u,codes[k],v);}
  }
  printf("biphase: %d errors of %d\n",error,tot);
  // false hits on noise and on black/white
  int false_hits=0; for(int r=0;r<5000;r++){uint32_t s[7];for(int i=0;i<7;i++)s[i]=rand()^(rand()<<16);uint32_t v;int st;if(biphase_read(s,&v,&st))false_hits++;}
  uint32_t black[7]={0},white[7];memset(white,0xff,28);uint32_t v;int st;
  printf("noise: %d false of 5000, black %d, white %d, light white %d black %d\n",false_hits,biphase_read(black,&v,&st),biphase_read(white,&v,&st),biphase_light(white,224),biphase_light(black,224));
  // A CC line (run-in + data) must not become biphase
  int cc_false=0; for(int r=0;r<500;r++){uint32_t s[7];memset(s,0,28);double t0=10.5+((double)rand()/RAND_MAX-0.5);double f=0.503496;
    for(int i=0;i<224;i++){double t=5.62+i*TS;int b=0; if(t>t0&&t<t0+7/f) b=sin(2*M_PI*f*(t-t0))>0; else if(t>=t0+7/f){int bit=(int)((t-t0-7/f)*f); int bits[19]={0,0,1}; srand(r*31+bit); if(bit>=3&&bit<19)bits[bit]=rand()&1; b=bit<19?bits[bit]:0;} if(b)s[i>>5]|=1u<<(i&31);}
    uint32_t vv;int ss; if(biphase_read(s,&vv,&ss))cc_false++; }
  printf("CC lines read as biphase: %d of 500\n",cc_false);
  printf("kinds: %s %s %s %s %s %s\n",biphase_kind(0x88FFFF),biphase_kind(0xF12345),biphase_kind(0xF0DD12),biphase_kind(0x823DDD),biphase_kind(0x8AE512),biphase_kind(0x8DC123));
  return error!=0;
}
