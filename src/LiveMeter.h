#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "SignalScale.h"

namespace LiveRF {

// RSSI is in tenths of a dBµV. Keep the same 94 dB scale and numeric
// conversions as the receiver's regular meter, independent of FFT gain.
class Meter {
public:
  static constexpr int top=101, height=18, width=318, start=46, length=174;
  static constexpr int missing=-32768;
  static int displayLevel(int raw,int unit) {
    return unit==1 ? (raw*100+10875)/100 : unit==2 ? raw-1088 : raw;
  }
  static void format(int raw,int unit,char *s,int ns,char *v,int nv) {
    if (raw==missing) {
      snprintf(s,ns,"S-");
      snprintf(v,nv,"--.-");
      return;
    }
    if (raw>=350) snprintf(s,ns,"S9+%d",(raw-340)/10);
    else snprintf(s,ns,"S%d",(raw+200)/60);
    const int n=displayLevel(raw,unit), a=n<0?-n:n;
    snprintf(v,nv,"%s%d.%d",n<0?"-":"",a/10,a%10);
  }

  void sample(int raw,int32_t dial,uint32_t now) {
    if (raw< -200 || raw>1200) return;
    if (!have || tuned!=dial || now-stamp>600) value=raw*8;
    else {
      const int d=raw*8-value;
      value+=d>0 ? (d+1)/2 : (d-2)/4;
    }
    stamp=now;
    tuned=dial;
    have=true;
  }
  int level(uint32_t now,int32_t dial) const {
    if (!have || tuned!=dial || now-stamp>600) return missing;
    return (value+(value<0?-4:4))/8;
  }
  void invalidate() { painted=false; }
  int shown() const { return painted?old:missing; }

  // Use the existing FONT16 VLW data without loading a sprite or a
  // second font into RAM. The glyph directory is indexed once per view.
  void bind(const uint8_t *font) {
    if (bound) return;
    const int count=read(font);
    const uint8_t *p=font+24, *bitmap=p+28*count;
    for(int i=0;i<count;++i,p+=28) {
      const int ch=read(p), h=read(p+4), w=read(p+8);
      const int id=index(ch==0x03bc ? 'u' : ch);
      if (id>=0 && ch!='u') {
        Glyph &g=glyph[id];
        g.data=bitmap; g.h=h; g.w=w;
        g.advance=ch>='0' && ch<='9'?8:read(p+12);
        g.top=14-read(p+16);
        g.left=read(p+20);
      }
      bitmap+=w*h;
    }
    bound=true;
  }

  template<class TFT> void draw(TFT &tft,uint16_t *line,int theme,int unit,int32_t dial,uint32_t now) {
    if (!bound) return;
    const int raw=level(now,dial);
    const bool full=!painted || theme!=look || unit!=units;
    if (!full && raw==old) return;
    if (!full && raw!=missing && old!=missing && dial==previous && now-last<90) return;
    const int fill=raw==missing ? 0 : sPixels(raw);
    const int prior=old==missing ? 0 : sPixels(old);
    char s[10],number[12];
    format(raw,unit,s,sizeof(s),number,sizeof(number));
    look=theme; units=unit;
    tft.startWrite();
    if (full) {
      tft.setAddrWindow(1,top,width,height);
      for (int y=0;y<height;++y) {
        for(int x=0;x<width;++x) line[x]=(y==height-1?border():bg());
        if (y<height-1) {
          tag(line,y,s,raw);
          bar(line,y,fill);
          label(line,y,number);
        }
        tft.pushPixels(line,width);
      }
    } else {
      // The graduations, units and separators don't move. Update just
      // the changing parts in contiguous rectangles without clearing.
      if (strcmp(s,previousTag)) {
        tft.setAddrWindow(1,top,44,17);
        for(int y=0;y<17;++y) {
          for(int x=0;x<44;++x) line[x]=bg();
          tag(line,y,s,raw);
          tft.pushPixels(line,44);
        }
      }
      if (prior!=fill) {
        tft.setAddrWindow(1+start,top+1,length,5);
        bar(line,1,fill);
        for(int y=1;y<=5;++y) tft.pushPixels(line+start,length);
      }
      tft.setAddrWindow(1+226,top,52,17);
      for(int y=0;y<17;++y) {
        for(int x=226;x<278;++x) line[x]=bg();
        label(line,y,number);
        tft.pushPixels(line+226,52);
      }
    }
    tft.endWrite();
    strcpy(previousTag,s);
    old=raw; previous=dial; last=now; painted=true;
  }

private:
  bool have=false, painted=false, bound=false;
  int value=0,old=missing,look=1,units=0;
  int32_t tuned=0,previous=0;
  uint32_t stamp=0,last=0;
  char previousTag[10]={};
  struct Glyph {
    const uint8_t *data;
    uint8_t w,h,advance;
    int8_t top,left;
  };
  Glyph glyph[21]={};
  static int index(int ch) {
    const char *alphabet="0123456789S+-.dBuVfm";
    if (ch<=0 || ch>127) return -1;
    const char *p=strchr(alphabet,ch);
    return p ? int(p-alphabet) : -1;
  }
  static int read(const uint8_t *p) {
    return int32_t((uint32_t(p[0])<<24)|(uint32_t(p[1])<<16)|(uint32_t(p[2])<<8)|p[3]);
  }
  uint16_t bg() const { return look==1?0x0863:look==2?0x0842:0xEFFF; }
  uint16_t border() const { return look==1?0x21C9:look==2?0x31C7:0xA5F8; }
  uint16_t ink() const { return look==1?0xB7BF:look==2?0xFF11:0x0019; }
  uint16_t muted() const { return look==1?0x76DF:look==2?0xCE79:0x0849; }
  uint16_t warm() const { return look?0xFE44:0xB180; }
  static uint16_t mix(uint16_t a,uint16_t b,int alpha) {
    const int inv=255-alpha;
    const int r=((a>>11)*inv+(b>>11)*alpha+127)/255;
    const int g=(((a>>5)&63)*inv+((b>>5)&63)*alpha+127)/255;
    const int blue=((a&31)*inv+(b&31)*alpha+127)/255;
    return (r<<11)|(g<<5)|blue;
  }
  void text(uint16_t *line,int y,int pos,const char *str,uint16_t color,int align) const {
    int w=0;
    for(const char *p=str;*p;++p) w+=glyph[index(*p)].advance;
    int x=pos-(w*align)/2;
    for(;*str;++str) {
      const Glyph &g=glyph[index(*str)];
      const int row=y-g.top;
      if(row>=0 && row<g.h) {
        const uint8_t *data=g.data+row*g.w;
        for(int i=0;i<g.w;++i) line[x+g.left+i]=mix(bg(),color,data[i]);
      }
      x+=g.advance;
    }
  }
  void tag(uint16_t *line,int y,const char *s,int raw) const {
    text(line,y,22,s,raw>=350?warm():ink(),1);
  }
  void label(uint16_t *line,int y,const char *v) const {
    text(line,y,275,v,ink(),2);
    text(line,y,280,units==1?"dBf":units==2?"dBm":"dBuV",muted(),0);
  }
  void bar(uint16_t *line,int y,int fill) const {
    if (y>=1 && y<=5) {
      for(int i=0;i<length;++i) {
        uint16_t color=look==0?0xBEDA:look==1?0x222A:0x3186;
        if (i<fill) {
          if (i<sBoundary(54)) color=look==0?0x0394:look==1?0x16FB:0x2EF6;
          else if (i<sBoundary(74)) color=warm();
          else color=look?0xFA44:0xC805;
        }
        line[start+i]=i%4==3 ? bg() : color;
      }
    } else if (y==6 || y==7) {
      for(int k=6;k<=94;k+=k<54?6:10) {
        if (y==7 && k<=54 && (k%12)==0) continue;
        line[start+sBoundary(k)-1]=k<=54?muted():warm();
      }
    } else if(y>=9 && y<16) {
      // Native-pixel legends. The bar above uses the same sBoundary()
      // transitions as the standard meter (S9 at 34 dBµV).
      static const uint8_t bits[11][7]={
        {14,17,19,21,25,17,14},{4,12,4,4,4,4,14},{14,17,1,2,4,8,31},
        {30,1,1,14,1,1,30},{2,6,10,18,31,2,2},{31,16,16,30,1,1,30},
        {14,16,16,30,17,17,14},{31,1,2,4,8,8,8},{14,17,17,14,17,17,14},
        {14,17,17,15,1,1,14},{0,4,4,31,4,4,0}};
      auto digit=[&](int cx,int d,uint16_t c) {
        for(int i=0;i<5;++i) if (bits[d][y-9]&(16>>i)) line[cx-2+i]=c;
      };
      for(int s=1;s<=9;s+=2) digit(start+sBoundary(s*6)-1,s,muted());
      for(int n=1;n<=3;n+=2) {
        const int cx=start+sBoundary(54+10*n)-1;
        digit(cx-6,10,warm()); digit(cx,n,warm()); digit(cx+6,0,warm());
      }
    }
  }
};
}
