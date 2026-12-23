/*
 * PVRTC (version 1), which Apple's GPUs read by themselves and Adreno does not: older games ship their pictures in it.
 * A level is unpacked to RGBA8 when it is uploaded, whole, which is also the only way Metal lets one be written.
 *
 * A block is 64 bits for 4x4 texels (4 bits each) or 8x4 (2 bits each): 32 bits of weights, then two colours. The colours of
 * the blocks are two small pictures that are enlarged smoothly, a block's colour standing at its middle; every texel then
 * mixes the two by its weight. The picture repeats at its edges. Blocks lie in Z order.
 */
struct pvr_block { int8_t weight[4][8]; uint8_t mode; uint8_t a[4], b[4]; };   /* colours: r, g, b of 5 bits and alpha of 4 */

static void pvr_colour(uint32_t c,bool second,uint8_t out[4])
{
   /* the first colour has a bit less of blue: its lowest bit says how the weights are meant */
   const bool opaque=c>>15&1;
   if(opaque) {
      out[0]=c>>10&31;out[1]=c>>5&31;out[2]=second?c&31:(c>>1&15)<<1|(c>>4&1);out[3]=15;
   } else {
      const unsigned r=c>>8&15,g=c>>4&15,b=second?c&15:(c>>1&7);
      out[0]=r<<1|r>>3;out[1]=g<<1|g>>3;out[2]=second?b<<1|b>>3:b<<2|b>>1;out[3]=(c>>12&7)<<1;
   }
}
static void pvr_read_block(const uint8_t *from,bool two,struct pvr_block *p)
{
   uint32_t bits=from[0]|from[1]<<8|from[2]<<16|(uint32_t)from[3]<<24;
   const uint32_t colours=from[4]|from[5]<<8|from[6]<<16|(uint32_t)from[7]<<24;
   static const uint8_t mix[4]={0,3,5,8};
   const bool other=colours&1;
   pvr_colour(colours&0xffff,false,p->a);pvr_colour(colours>>16,true,p->b);
   p->mode=0;
   if(!two) {
      for(unsigned y=0;y<4;y++)for(unsigned x=0;x<4;x++,bits>>=2) {
         const unsigned v=bits&3;
         p->weight[y][x]=!other?mix[v]:v==0?0:v==3?8:v==1?4:-4;   /* below zero: half way, and see-through */
      }
   } else if(!other) {
      for(unsigned y=0;y<4;y++)for(unsigned x=0;x<8;x++,bits>>=1)p->weight[y][x]=bits&1?8:0;
   } else {
      /* every second texel has a weight, the others are between their neighbours: all four, or those of one direction */
      p->mode=1;
      if(bits&1) {
         p->mode=bits&1u<<20?3:2;
         bits=bits&1u<<21?bits|1u<<20:bits&~(1u<<20);
      }
      bits=bits&2?bits|1:bits&~1u;
      for(unsigned y=0;y<4;y++)for(unsigned x=0;x<8;x++) {
         if((x^y)&1){p->weight[y][x]=0;continue;}
         p->weight[y][x]=mix[bits&3];bits>>=2;
      }
   }
}
static unsigned pvr_place(unsigned x,unsigned y,unsigned across,unsigned down)
{
   unsigned at=0,bit=0;
   const unsigned both=MIN2(across,down);
   for(unsigned i=1;i<both;i<<=1,bit++)at|=((y&i)?1u:0)<<2*bit|((x&i)?2u:0)<<2*bit;
   return at|((across>down?x:y)>>bit)<<2*bit;
}
static size_t pvr_bytes(unsigned w,unsigned h,bool two)
{
   return (size_t)MAX2(w/(two?8:4),2)*MAX2(h/4,2)*8;
}
/* a level of w x h; false: the sizes are not powers of two, or no memory */
static bool pvr_unpack(const uint8_t *from,unsigned w,unsigned h,bool two,bool alpha,uint8_t *to,size_t stride)
{
   const unsigned bw=two?8:4,across=MAX2(w/bw,2),down=MAX2(h/4,2),scale=bw*4;
   if(!w || !h || w&(w-1) || h&(h-1))return false;
   struct pvr_block *block=malloc(sizeof(*block)*across*down);
   if(!block)return false;
   for(unsigned y=0;y<down;y++)for(unsigned x=0;x<across;x++)
      pvr_read_block(from+(size_t)pvr_place(x,y,across,down)*8,two,&block[y*across+x]);
   for(unsigned y=0;y<h;y++)for(unsigned x=0;x<w;x++) {
      /* the four blocks whose middles lie around the texel */
      const unsigned sx=x+across*bw-bw/2,sy=y+down*4-2,fx=sx%bw,fy=sy%4;
      const unsigned x0=sx/bw%across,y0=sy/4%down,x1=(x0+1)%across,y1=(y0+1)%down;
      const struct pvr_block *q[4]={&block[y0*across+x0],&block[y0*across+x1],&block[y1*across+x0],&block[y1*across+x1]};
      const unsigned part[4]={(bw-fx)*(4-fy),fx*(4-fy),(bw-fx)*fy,fx*fy};
      const struct pvr_block *own=&block[y/4%down*across+x/bw%across];
      const unsigned ix=x%bw,iy=y%4;
      int weight=own->weight[iy][ix];
      if(own->mode && (ix^iy)&1) {
#define PVR_WEIGHT(X,Y) block[((Y)/4%down)*across+(X)/bw%across].weight[(Y)%4][(X)%bw]
         const unsigned tx=x+across*bw,ty=y+down*4;
         const int side=PVR_WEIGHT(tx-1,ty)+PVR_WEIGHT(tx+1,ty),over=PVR_WEIGHT(tx,ty-1)+PVR_WEIGHT(tx,ty+1);
         weight=own->mode==1?(side+over+2)/4:own->mode==2?(side+1)/2:(over+1)/2;
#undef PVR_WEIGHT
      }
      const bool clear=weight<0;
      if(clear)weight=4;
      uint8_t *t=to+y*stride+(size_t)x*4;
      for(unsigned k=0;k<4;k++) {
         unsigned a=0,b=0;
         for(unsigned i=0;i<4;i++){a+=q[i]->a[k]*part[i];b+=q[i]->b[k]*part[i];}
         /* to 8 bits, the top bits again below */
         const unsigned wide=scale==16?1:2;
         a=k<3?(a>>wide)+(a>>(wide+5)):(a>>(wide-1))+(a>>(wide+3));
         b=k<3?(b>>wide)+(b>>(wide+5)):(b>>(wide-1))+(b>>(wide+3));
         t[k]=(a*(8-weight)+b*weight)>>3;
      }
      if(!alpha)t[3]=255;
      else if(clear)t[3]=0;
   }
   free(block);
   return true;
}
