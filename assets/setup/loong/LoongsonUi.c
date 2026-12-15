/** @file
  Loongson Education Pi LA. One pixel canvas, shared layout for paint and input.
  Destination format is EFI BLT BGR0. Freestanding, integer-only rendering.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include "LoongsonUi.h"
#ifndef STATIC
#define STATIC static
#endif
#ifndef CONST
#define CONST const
#endif
#include "ModernSetupHomeBackground.generated.h"
#include "LoongsonMark.generated.h"
typedef struct {
  UINT16 Size, Code;
  UINT8 W,H;
  signed char Left, Top;
  UINT8 Advance;
  UINT32 Offset;
} LA_GLYPH;
#include "LoongsonGlyphs.generated.h"

enum { Ink=0x0b101a, Panel=0x151d2a, Edge=0x2a3545, White=0xf6f8ff, Muted=0xabb7c9,
       Steel=0x8998b1, Red=0xff4853, Soft=0xff7679, Jade=0x54dfbd };
static int mn (int a,int b) {return a<b?a:b;}
static int mx (int a,int b) {return a>b?a:b;}
static int sx (const LA_VIEW *v,int x) {return (x*v->W+960)/1920;}
static int sy (const LA_VIEW *v,int y) {return (y*v->H+540)/1080;}
static UINT32 mix (UINT32 a,UINT32 b,int q) {
  UINT32 t=(UINT32)q, s=256-t;
  return ((((a&0xff00ff)*s+(b&0xff00ff)*t)>>8)&0xff00ff) |
         ((((a&0x00ff00)*s+(b&0x00ff00)*t)>>8)&0x00ff00);
}
int LaSupported (int w,int h) {
  return w>=1280 && h>=720 && w<=3840 && h<=2160 && w*10>=h*14 && w*10<=h*22;
}
LA_BOX LaScaled (int w,int h,LA_BOX b) {
  int x=(b.X*w+960)/1920,y=(b.Y*h+540)/1080;
  return (LA_BOX){x,y,((b.X+b.W)*w+960)/1920-x,((b.Y+b.H)*h+540)/1080-y};
}
LA_BOX LaTab (int i) {return (LA_BOX){435+i*206,0,206,108};}
LA_BOX LaArea (void) {return (LA_BOX){416,218,1432,752};}
LA_BOX LaRail (int i) {return (LA_BOX){72,218+78*i,310,66};}
LA_BOX LaCard (int i,int count) {
  int row,n,col,width;
  if (i==0) return (LA_BOX){138,470,236,72};
  row=(i-1)/3;col=(i-1)%3;n=mn(3,count-1-row*3);
  if (n<1 || col>=n || i>=count) return (LA_BOX){0,0,0,0};
  width=(1796/n)-20;
  return (LA_BOX){72+1796*col/n, (count>7?663:686)+row*(count>7?105:146),width,count>7?94:126};
}
// Directions: up, down, left, right. -1 returns focus to the tabs.
int LaMove (int i,int n,int dir) {
  if (dir==0) return i==0?-1:(i<=3?0:i-3);
  if (dir==1) return i==0?1:(i+3<n?i+3:(((i-1)/3<(n-2)/3)?n-1:i));
  if (dir==2) return i>0 && (i-1)%3 ? i-1:i;
  return i>0 && i+1<n && (i-1)%3<2?i+1:i;
}
static void put (LA_VIEW *v,int x,int y,UINT32 c,int q) {
  if ((unsigned)x<(unsigned)v->W && (unsigned)y<(unsigned)v->H && q>0) {
    UINT32 *s=v->Pixels+y*v->W+x;
    *s=q>=256?c:mix(*s,c,q);
  }
}
static void rectPx (LA_VIEW *v,LA_BOX b,UINT32 color) {
  int r=mn(v->W,b.X+b.W),yend=mn(v->H,b.Y+b.H),left=mx(0,b.X);
  for(int y=mx(0,b.Y);y<yend;++y) {
    UINT32 *p=v->Pixels+y*v->W;
    for (int x=left;x<r;++x)p[x]=color;
  }
}
static void rect (LA_VIEW *v,int x,int y,int w,int h,UINT32 c) {
  LA_BOX b=LaScaled(v->W,v->H,(LA_BOX){x,y,w,h});
  if (w>0 && b.W<1)b.W=1;
  if (h>0 && b.H<1)b.H=1;
  rectPx(v,b,c);
}
// Anti-alias just the rounded corners, never the full interior.
static void roundPx (LA_VIEW *v, LA_BOX b,int r,UINT32 top,UINT32 bottom) {
  int t,u,j,k;
  if(b.W<1 || b.H<1)return;
  r=mn(r,mn(b.W/2,b.H/2));
  for(j=0;j<b.H;++j) {
    UINT32 c=(top==bottom)?top:mix(top,bottom,(256*j)/b.H);
    int edge=mn(j,b.H-1-j);
    t=edge<r?r:0;
    rectPx(v,(LA_BOX){b.X+t,b.Y+j,b.W-t*2,1},c);
    if (t) {
      u=(r-edge)*2-1;
      for(k=0;k<t;k++){
        int z=(r-k)*2-1;
        int a=128+((4*r*r-u*u-z*z)*32)/r;
        put(v,b.X+k,b.Y+j,c,a); put(v,b.X+b.W-1-k,b.Y+j,c,a);
      }
    }
  }
}
static void box (LA_VIEW *v,LA_BOX a,int r,UINT32 border,UINT32 top,UINT32 bottom,int width) {
  LA_BOX b=LaScaled(v->W,v->H,a);
  int rad=sy(v,r),s=width?mx(1,sy(v,width)):0;
  if(s)roundPx(v,b,rad,border,border);
  roundPx(v,(LA_BOX){b.X+s,b.Y+s,b.W-2*s,b.H-2*s},mx(0,rad-s),top,bottom);
}
static const LA_GLYPH *glyph (int size,int code) {
  int lo=0,hi=sizeof(mLaGlyphs)/sizeof(*mLaGlyphs);
  while(lo<hi) {
    int mid=(lo+hi)/2;
    const LA_GLYPH *g=&mLaGlyphs[mid];
    if(g->Size==size && g->Code==code)return g;
    if(g->Size<size || (g->Size==size && g->Code<code))lo=mid+1;else hi=mid;
  }
  return (size==20)?NULL:glyph(20,code);
}
static int advance (const CHAR16 *s,int size,int spacing) {
  int len=0;
  if (!s)return 0;
  while(*s) {
    const LA_GLYPH *g=glyph(size,*s++);
    len+=(g?g->Advance:size)+spacing;
  }
  return mx(0,len-spacing);
}
static void letter(LA_VIEW *v,int x,int base,const LA_GLYPH *g,UINT32 c) {
  int w=mx(1,sx(v,g->W)),h=mx(1,sy(v,g->H));
  if(g->H==0||g->W==0)return;
  int xx=sx(v,x+g->Left),yy=sy(v,base+g->Top);
  for(int j=0;j<h;++j) {
    int row=((j*2+1)*g->H/(2*h))*g->W;
    for(int i=0;i<w;++i) {
      int k=row+(i*2+1)*g->W/(2*w);
      UINT8 val=mLaAlpha[g->Offset+(k>>1)];
      int a=k&1?val&15:val>>4;
      if (a) put(v,xx+i,yy+j,c,a==15?256:a*17);
    }
  }
}
static int text (LA_VIEW *v,int x,int center,int size,UINT32 c,const CHAR16 *s,int gap,int maxWidth) {
  int left=x,base=center+(size*37+50)/100;
  if(!s)return x;
  while(*s) {
    const LA_GLYPH *g=glyph(size,*s++);
    if (!g)g=glyph(20,'?');
    if (!g)break;
    if(maxWidth>0 && x+g->Advance>left+maxWidth)break;
    letter(v,x,base,g,c);
    x+=g->Advance+gap;
  }
  return x;
}
static void center (LA_VIEW *v,int x,int y,int sz,UINT32 color,const CHAR16 *msg,int gap) {
  text(v,x-advance(msg,sz,gap)/2,y,sz,color,msg,gap,0);
}
static void right (LA_VIEW *v,int x,int y,int sz,UINT32 color,const CHAR16 *msg,int gap) {
  text(v,x-advance(msg,sz,gap),y,sz,color,msg,gap,0);
}
// Rounded strokes in a 24-unit icon grid. Distances use 1/4 pixel units.
typedef struct {LA_VIEW *V; int X,Y,D,T;UINT32 C;} PEN;
static void line (PEN p,int x0,int y0,int x1,int y1) {
  LA_VIEW *v=p.V;
  int ax=(p.X*24+p.D*x0)*v->W/11520, ay=(p.Y*24+p.D*y0)*v->H/6480;
  int bx=(p.X*24+p.D*x1)*v->W/11520, by=(p.Y*24+p.D*y1)*v->H/6480;
  int dx=bx-ax,dy=by-ay,den=mx(1,dx*dx+dy*dy),r=mx(3,(p.T*v->H+540)/1080);
  int xL=(mn(ax,bx)-r-4)/4,xR=(mx(ax,bx)+r+4)/4;
  int yT=(mn(ay,by)-r-4)/4,yB=(mx(ay,by)+r+4)/4;
  for(int y=yT;y<=yB;++y)for(int x=xL;x<=xR;++x) {
    int u=x*4+2-ax,t=y*4+2-ay;
    int k=mn(den,mx(0,u*dx+t*dy));
    int px=u-dx*k/den,py=t-dy*k/den;
    int dist=px*px+py*py;
    if (dist<=(r+2)*(r+2))put(v,x,y,p.C,128+32*(r*r-dist)/r);
  }
}
static void ring(PEN p,int x,int y,int radius) {
  int cx=(p.X*24+p.D*x)*p.V->W/11520,cy=(p.Y*24+p.D*y)*p.V->H/6480;
  int r=mx(1,radius*p.D*p.V->H/6480),w=mx(3,(p.T*p.V->H+540)/1080);
  int range=r+w+4;
  for(int j=(cy-range)/4;j<=(cy+range)/4;j++)for(int i=(cx-range)/4;i<=(cx+range)/4;i++) {
    int a=i*4+2-cx,b=j*4+2-cy,s=a*a+b*b;
    int f=128+(s-(r-w)*(r-w))*32/mx(1,r-w);
    int g=128+((r+w)*(r+w)-s)*32/(r+w);
    put(p.V,i,j,p.C,mn(f,g));
  }
}
enum {House,Adjust,Drive,Shield,Leave,Monitor,Activity,Chip,Power,Gauge,Arrow,Chevron,
      Thermometer,KeyUp,KeyDown,KeyLeft,KeyRight,Folder,EnterKey,Globe};
static void symbol (LA_VIEW *v,int name,int x,int y,int d,UINT32 c) {
  PEN p={v,x-d/2,y-d/2,d,d>32?5:4,c};
#define L(a,b,e,f) line(p,a,b,e,f)
#define O(a,b,r) ring(p,a,b,r)
  switch(name) {
    case House:
      L(2,10,12,2);L(12,2,22,10);L(4,9,4,21);L(4,21,9,21);L(9,21,9,14);
      L(9,14,15,14);L(15,14,15,21);L(15,21,20,21);L(20,21,20,9);break;
    case Adjust:
      L(3,6,6,6);L(10,6,21,6);O(8,6,2);L(3,12,14,12);O(16,12,2);L(18,12,21,12);
      L(3,18,7,18);O(9,18,2);L(11,18,21,18);break;
    case Drive:
      L(2,14,6,4);L(6,4,18,4);L(18,4,22,14);L(2,14,22,14);L(2,14,2,20);
      L(2,20,22,20);L(22,14,22,20);L(6,17,6,17);L(10,17,10,17);break;
    case Shield:
      L(12,2,21,6);L(21,6,20,14);L(20,14,17,18);L(17,18,12,22);L(12,22,7,18);
      L(7,18,4,14);L(4,14,3,6);L(3,6,12,2);L(8,12,11,15);L(11,15,16,9);break;
    case Leave:
      L(10,3,4,3);L(4,3,4,21);L(4,21,10,21);L(10,12,22,12);
      L(17,7,22,12);L(22,12,17,17);break;
    case Monitor:
      L(2,4,22,4);L(2,4,2,17);L(2,17,22,17);L(22,17,22,4);L(12,17,12,21);L(8,21,16,21);break;
    case Activity:
      L(1,13,6,13);L(6,13,10,4);L(10,4,14,20);L(14,20,17,10);L(17,10,19,13);L(19,13,23,13);break;
    case Chip:
      L(5,5,19,5);L(5,19,19,19);L(5,5,5,19);L(19,5,19,19);
      for (int i=8;i<=16;i+=4) {L(2,i,5,i);L(19,i,22,i);L(i,2,i,5);L(i,19,i,22);}
      L(9,9,15,9);L(9,9,9,15);L(9,15,15,15);L(15,15,15,9);break;
    case Power:
      L(12,2,12,11); L(7,5,4,8);L(4,8,3,13);L(3,13,5,18);L(5,18,9,21);L(9,21,15,21);
      L(15,21,19,18);L(19,18,21,13);L(21,13,20,8);L(20,8,17,5);break;
    case Gauge:
      L(3,18,2,14);L(2,14,3,9);L(3,9,7,5);L(7,5,12,4);L(12,4,17,5);
      L(17,5,21,9);L(21,9,22,14);L(22,14,21,18);L(3,18,21,18);
      L(12,14,17,9);O(12,14,1);L(6,11,7,11);L(11,8,11,9);break;
    case Arrow:case KeyRight:L(3,12,21,12);L(14,5,21,12);L(21,12,14,19);break;
    case KeyLeft:L(21,12,3,12);L(10,5,3,12);L(3,12,10,19);break;
    case KeyUp:L(12,21,12,3);L(5,10,12,3);L(12,3,19,10);break;
    case KeyDown:L(12,3,12,21);L(5,14,12,21);L(12,21,19,14);break;
    case Chevron:L(9,5,16,12);L(16,12,9,19);break;
    case Thermometer:O(12,17,4);L(10,13,10,4);L(10,4,12,2);L(12,2,14,4);L(14,4,14,13);L(12,16,12,18);break;
    case Folder:L(2,5,9,5);L(9,5,12,8);L(12,8,22,8);L(22,8,22,20);L(22,20,2,20);L(2,20,2,5);break;
    case EnterKey:L(21,5,21,14);L(21,14,3,14);L(9,8,3,14);L(3,14,9,20);break;
    default: O(12,12,10);L(2,12,22,12);L(12,2,8,12);L(8,12,12,22);L(12,2,16,12);L(16,12,12,22);break;
  }
#undef O
#undef L
}
static void brand (LA_VIEW *v) {
  LA_BOX a=LaScaled(v->W,v->H,(LA_BOX){72,30,181,48});
  for(int y=0;y<a.H;y++)for(int x=0;x<a.W;x++) {
    int source=((y*MARK_HEIGHT/a.H)*MARK_WIDTH+x*MARK_WIDTH/a.W)*4;
    int alpha=mLoongsonMark[source+3];
    put(v,a.X+x,a.Y+y,0xf52b39,alpha+(alpha>>7));
  }
  rect(v,284,37,1,34,0x35404e);
  text(v,312,54,23,0xdde5f2,L"UEFI",2,0);
}
void LaLiveTime (LA_VIEW *v) {
  if (v->Time && v->Time[0])right(v,1848,54,20,White,v->Time,1);
  else right(v,1848,54,20,0xc6d0dd,L"LoongArch64",0);
}
static void header (LA_VIEW *v) {
  static const CHAR16 *zh[]={L"主页",L"高级",L"启动",L"安全",L"退出"};
  static const CHAR16 *en[]={L"Home",L"Advanced",L"Boot",L"Security",L"Exit"};
  rect(v,0,0,1920,108,0x0f1520);
  rect(v,0,107,1920,1,Edge);
  brand(v);
  for(int i=0;i<5;i++){
    LA_BOX a=LaTab(i);
    int middle=a.X+a.W/2,active=v->Tab==i;
    const CHAR16 *word=(v->Zh?zh:en)[i];
    int n=advance(word,23,v->Zh?3:0);
    if(active) {
      for(int j=0;j<81;++j)
        rect(v,a.X+27,26+j,a.W-54,1,mix(0x0f1520,0x64202e,j*j/100));
      rect(v,a.X+27,104,a.W-54,4,Red);
    }
    symbol(v,i,middle-n/2-7,54,26,active?Red:0x91a0b8);
    text(v,middle-n/2+20,54,23,active?White:Muted,word,v->Zh?3:0,0);
  }
  if(v->Thermal){
    symbol(v,Thermometer,1568,53,24,0x9eafc5);
    text(v,1591,54,20,0xe4eaf2,v->Temp,0,84);
  }
  rect(v,1680,40,1,28,0x354050);
  LaLiveTime(v);
}
static void key (LA_VIEW *v,int left,int width,const CHAR16 *name,int ico) {
  box(v,(LA_BOX){left,1018,width,34},6,0x394557,0x202a38,0x192230,1);
  if(name)center(v,left+width/2,1034,17,White,name,0);
  else symbol(v,ico,left+width/2,1035,19,0xdfe7f5);
}
void LaFinish (LA_VIEW *v) {
  rect(v,0,994,1920,86,0x0f1520);
  rect(v,0,994,1920,1,Edge);
  key(v,72,37,NULL,KeyLeft);key(v,115,37,NULL,KeyRight);
  text(v,168,1034,20,Muted,(v->Focus && !v->Page)?(v->Zh?L"横向移动":L"Move"):(v->Zh?L"切换分类":L"Switch tab"),0,0);
  key(v,316,37,NULL,KeyUp);key(v,359,37,NULL,KeyDown);
  text(v,412,1034,20,Muted,(!v->Focus && v->Tab==1)?(v->Zh?L"切换页面":L"Subpage"):(v->Zh?L"移动选择":L"Navigate"),0,0);
  key(v,560,78,L"Enter",0);
  text(v,653,1034,20,Muted,v->Zh?(v->Focus?L"确认":L"进入"):L"Select",0,0);
  key(v,766,56,L"Esc",0);
  text(v,837,1034,20,Muted,v->Focus?(v->Zh?L"返回":L"Back"):(v->Zh?L"继续启动":L"Continue"),0,0);
  right(v,1848,1034,17,Steel,L"LOONGSON   /   EDUCATION PI LA",2);
}
static void artwork(LA_VIEW *v) {
  LA_BOX b=LaScaled(v->W,v->H,(LA_BOX){648,144,1200,462});
  int rad=sy(v,24);
  for(int j=0;j<b.H;j++){
    int row=(j*HOME_BACKGROUND_HEIGHT/b.H)*HOME_BACKGROUND_WIDTH;
    int yd=mn(j,b.H-1-j),cut=0;
    if(yd<rad)while(cut<rad && (rad-cut)*(rad-cut)+(rad-yd)*(rad-yd)>rad*rad)++cut;
    UINT32 *dst=v->Pixels+(j+b.Y)*v->W+b.X;
    for(int i=0;i<b.W-cut;++i){
      int p=(row+i*HOME_BACKGROUND_WIDTH/b.W)*2;
      UINT32 bits=mHomeRgb565[p]|(mHomeRgb565[p+1]<<8);
      UINT32 pix=((bits&0xf800)<<8)|((bits&0x7e0)<<5)|((bits&31)<<3);
      pix|=(pix>>5)&0x070307;
      if(i<b.W/6)pix=mix(dst[i],pix,i*1536/b.W);
      dst[i]=pix;
    }
  }
}
static void home(LA_VIEW *v) {
  static const CHAR16 *titles[]={L"继续启动",L"启动选项",L"设备管理",L"平台状态",L"固件信息",L"电源管理",L"性能设置",L"硬件清单"};
  static const CHAR16 *etitles[]={L"Continue",L"Boot options",L"Devices",L"Platform status",L"Firmware",L"Power",L"Performance",L"Inventory"};
  static const int icons[]={Arrow,Drive,Monitor,Activity,Chip,Power,Gauge,Folder};
  const CHAR16 *sub[]={NULL,v->Boot,v->Devices,v->Health,v->Firmware,
    v->Zh?L"温度与供电":L"Thermal and power",v->Zh?L"处理器与内存":L"Processor and memory",v->Zh?L"平台设备":L"Hardware inventory"};
  LA_BOX go=LaCard(0,v->Count);
  box(v,(LA_BOX){72,144,1776,462},24,0x293344,0x171e2b,0x101823,1);
  artwork(v);
  rect(v,138,202,42,4,Red);
  text(v,198,203,17,0xe1a2a7,L"LOONGSON  EDUCATION  PI",3,0);
  int end=text(v,134,286,68,White,v->Zh?L"龙芯教育派":L"Education Pi",v->Zh?2:0,0);
  text(v,end+19,286,68,Red,L"LA",0,0);
  text(v,138,367,20,Muted,v->Zh?L"处理器":L"Processor",0,0);
  text(v,138,411,27,White,L"2K1000LA",0,0);
  rect(v,333,360,1,62,0x364252);
  text(v,376,367,20,Muted,v->Zh?L"可用内存":L"Memory",0,0);
  text(v,376,411,27,White,v->Memory,0,183);
  rect(v,562,360,1,62,0x364252);
  text(v,604,367,20,Muted,v->Zh?L"显示分辨率":L"Resolution",0,0);
  text(v,604,411,27,White,v->Resolution,0,237);
  if(v->Focus && !v->Selected)
    box(v,(LA_BOX){go.X-7,go.Y-7,go.W+14,go.H+14},17,White,0x161d2b,0x161d2b,3);
  box(v,go,11,0xff5960,0xea3444,0xd92434,1);
  text(v,go.X+34,go.Y+35,23,0xffffff,v->Zh?titles[0]:etitles[0],v->Zh?2:0,0);
  symbol(v,Arrow,go.X+go.W-40,go.Y+36,26,White);
  int lineY=(v->Count>7)?632:646;
  text(v,72,lineY,27,White,v->Zh?L"快捷设置":L"Quick settings",1,0);
  int x=v->Zh?218:320;
  rect(v,x,lineY,1582-x,1,Edge);
  int badgeX=1838-advance(v->Health,17,0);
  box(v,(LA_BOX){badgeX-22,lineY-4,9,9},5,0,v->Ready?Jade:Soft,v->Ready?Jade:Soft,0);
  text(v,badgeX,lineY,17,Muted,v->Health,0,0);
  for(int i=1;i<v->Count && i<8;i++) {
    LA_BOX a=LaCard(i,v->Count);
    int mid=a.Y+a.H/2,sel=v->Focus && v->Selected==i;
    box(v,a,15,sel?Red:0x2c3747,sel?0x392432:0x192231,sel?0x281c29:0x151d2a,sel?3:1);
    box(v,(LA_BOX){a.X+26,mid-32,64,64},15,0,sel?0xe42f41:0x253143,sel?0xd42636:0x202b3d,0);
    symbol(v,icons[i],a.X+58,mid,35,sel?White:0xd8e2f4);
    text(v,a.X+115,mid-17,23,White,v->Zh?titles[i]:etitles[i],1,a.W-195);
    text(v,a.X+115,mid+20,20,sel?0xecd5dc:Muted,i==3?(v->Zh?L"自检与诊断":L"Platform diagnostics"):sub[i],0,a.W-184);
    symbol(v,Chevron,a.X+a.W-40,mid,21,sel?White:Steel);
  }
}
static void detail(LA_VIEW *v) {
  static const CHAR16 *z[]={L"主页",L"系统信息",L"启动选项",L"设备管理",L"安全状态",L"固件信息",L"平台诊断",L"平台管理",L"电源管理",L"性能设置",L"快捷配置",L"硬件清单",L"界面偏好",L"退出与重启",L"配置目录"};
  static const CHAR16 *e[]={L"Home",L"System information",L"Boot options",L"Devices",L"Security",L"Firmware",L"Diagnostics",L"Management",L"Power",L"Performance",L"Quick settings",L"Inventory",L"Preferences",L"Exit and restart",L"Settings catalog"};
  static const CHAR16 *section[]={L"OVERVIEW",L"ADVANCED",L"BOOT",L"SECURITY",L"EXIT"};
  static const int adv[]={3,14,10,6,12};
  static const int basic[]={0,1};
  const CHAR16 *const *labels=v->Zh?z:e;
  int n=v->Tab==1?5:(v->Tab==0?2:1);
  int active=(v->Page==5)?3:((v->Page==8||v->Page==9)?10:((v->Page==7||v->Page==11)?6:v->Page));
  text(v,74,161,20,Steel,section[v->Tab],3,0);
  rect(v,72,187,50,3,Red);
  text(v,416,160,36,White,labels[v->Page],1,0);
  for(int j=0;j<n;++j){
    LA_BOX b=LaRail(j);
    int dest=(v->Tab==1)?adv[j]:(v->Tab==0?basic[j]:v->Page);
    int sel=dest==active;
    if(sel){
      box(v,b,12,v->Focus?0x3d2d3a:0x6a3441,0x37232e,0x2d1e29,1);
      box(v,(LA_BOX){b.X+1,b.Y+15,4,b.H-30},2,0,Red,Red,0);
    }
    text(v,b.X+24,b.Y+32,sel?23:20,sel?White:Muted,labels[dest],0,b.W-70);
    if(sel)symbol(v,Chevron,b.X+b.W-28,b.Y+33,19,Red);
  }
  rect(v,72,884,304,1,Edge);
  symbol(v,Chip,93,930,30,Steel);
  text(v,126,915,20,Muted,L"LS2K1000LA",0,0);
  text(v,126,947,17,Steel,L"EDUCATION PI",2,0);
}
void LaPanel(LA_VIEW *v,LA_BOX b){
  roundPx(v,b,sy(v,16),Edge,Edge);
  roundPx(v,(LA_BOX){b.X+1,b.Y+1,b.W-2,b.H-2},sy(v,15),Panel,Panel);
}
void LaRow(LA_VIEW *v, LA_BOX b, const CHAR16 *title,const CHAR16 *sub,const CHAR16 *state,int chosen){
  int x=(b.X*1920)/v->W,y=((b.Y*2+b.H)*540)/v->H,w=(b.W*1920)/v->W;
  int statew=mn(w/3,advance(state,20,0));
  if(chosen){
    roundPx(v,b,sy(v,10),0x422535,0x35202d);
    rect(v,x+2,y-15,4,30,Red);
  }else rectPx(v,(LA_BOX){b.X,b.Y+b.H-1,b.W,1},Edge);
  text(v,x+24,y-(sub?14:0),23,White,title,0,w-statew-90);
  if(sub)text(v,x+24,y+17,17,Muted,sub,0,w-statew-90);
  text(v,x+w-statew-24,y,20,chosen?Soft:Muted,state,0,statew);
}
void LaPaint(LA_VIEW *v){
  if(!v || !v->Pixels || !LaSupported(v->W,v->H) || v->Tab<0 || v->Tab>=5 || v->Page<0 || v->Page>=15)return;
  rect(v,0,0,1920,1080,Ink);
  header(v);
  if(v->Page==0)home(v);else detail(v);
}

/* Coordinates are in design pixels. Hit testing uses these same rectangles. */
LA_BOX LaExitItem(int i) {
  return (LA_BOX){416,218+166*i,1432,146};
}
LA_BOX LaSecurityItem(void) { return (LA_BOX){416,836,1432,126}; }

void LaExitPage(LA_VIEW *v,int selected,const CHAR16 *const *items,const CHAR16 *language) {
  static const CHAR16 *zh[]={L"离开设置界面，按当前启动顺序继续",L"进入 UEFI 的启动管理和维护菜单",
    L"重新启动教育派并重新初始化硬件",L"选择 UEFI 设置界面的显示语言"};
  static const CHAR16 *en[]={L"Leave setup and continue in the current boot order",L"Open the UEFI boot and maintenance menu",
    L"Restart the Education Pi and initialize hardware",L"Choose the language for UEFI setup"};
  static const int icons[]={Leave,Folder,Power,Globe};
  for(int i=0;i<4;++i) {
    LA_BOX b=LaExitItem(i);
    int y=b.Y+b.H/2,sel=v->Focus&&selected==i;
    box(v,b,16,sel?Red:Edge,sel?0x3c2533:0x192332,sel?0x281d29:Panel,sel?3:1);
    box(v,(LA_BOX){b.X+34,y-38,76,76},16,0,sel?0xe3293d:0x263246,sel?0xc92234:0x202b3c,0);
    symbol(v,icons[i],b.X+72,y,39,sel?White:0xd6dfec);
    text(v,b.X+142,y-19,27,White,items[i],0,920);
    text(v,b.X+142,y+25,20,Muted,v->Zh?zh[i]:en[i],0,920);
    if(i==3)right(v,1748,y,23,sel?White:Muted,language,0);
    symbol(v,i==3?KeyDown:Chevron,1791,y,27,sel?Soft:Steel);
  }
  text(v,418,933,20,Steel,v->Focus?(v->Zh?L"按 Enter 执行所选操作":L"Press Enter to use the selected action."):(v->Zh?L"按 Enter 进入操作列表":L"Press Enter to select an action."),0,1370);
}

static int unknown(const CHAR16 *s) {
  return !s||!*s||(s[0]=='N'&&s[1]=='/'&&s[2]=='A'&&!s[3]);
}
void LaSecurityPage(LA_VIEW *v,const CHAR16 *const *state,const CHAR16 *entry) {
  static const CHAR16 *z[]={L"安全启动",L"设置模式",L"平台密钥",L"密钥交换密钥",L"允许签名库",L"禁止签名库",L"可信计算接口",L"TrEE 协议"};
  static const CHAR16 *e[]={L"Secure Boot",L"Setup Mode",L"Platform Key",L"Key Exchange Key",L"Allowed signatures",L"Revoked signatures",L"Trusted computing",L"TrEE protocol"};
  static const CHAR16 *codes[]={L"SecureBoot",L"SetupMode",L"PK",L"KEK",L"db",L"dbx",L"TCG2",L"TrEE"};
  static const int order[]={0,1,6,7,2,3,4,5};
  for(int col=0;col<2;++col){
    int x=416+col*726;
    box(v,(LA_BOX){x,218,706,592},18,Edge,0x192332,Panel,1);
    symbol(v,col?Folder:Chip,x+49,269,34,Soft);
    text(v,x+83,269,27,White,col?(v->Zh?L"密钥与签名":L"Keys and signatures"):(v->Zh?L"启动与可信计算":L"Boot and trust"),0,582);
    for(int j=0;j<4;++j){
      int y=377+120*j,i=order[col*4+j],na=unknown(state[i]);
      rect(v,x+34,y-60,638,1,Edge);
      text(v,x+35,y-17,23,White,v->Zh?z[i]:e[i],0,385);
      text(v,x+35,y+22,17,Steel,codes[i],1,380);
      right(v,x+668,y,20,na?Muted:White,na?(v->Zh?L"未报告":L"Not reported"):state[i],0);
    }
  }
  LA_BOX b=LaSecurityItem();
  box(v,b,16,v->Focus?Red:Edge,v->Focus?0x3b2430:0x1c2636,v->Focus?0x2c1d29:Panel,v->Focus?3:1);
  symbol(v,Adjust,471,899,35,v->Focus?Soft:Muted);
  text(v,517,878,23,White,v->Zh?L"安全启动设置":L"Secure Boot configuration",0,810);
  text(v,517,919,20,Muted,v->Zh?L"“未报告”表示固件没有提供该项状态":L"Not reported means the firmware supplied no status for that item.",0,925);
  right(v,1808,899,23,v->Focus?Soft:Muted,entry,0);
}

void LaListHeading(LA_VIEW *v,const CHAR16 *primary,const CHAR16 *other) {
  text(v,457,265,23,White,primary,0,655);
  right(v,1809,265,20,Muted,other,0);
  rect(v,440,309,1384,1,Edge);
}
