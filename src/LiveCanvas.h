#pragma once
#include "LiveScope.h"
#include "LiveMeter.h"

namespace LiveRF {
// Only the moving trace and its fill need to cross SPI in every frame.
// Compare the last *displayed* heights, even if captures were coalesced.
class Canvas {
  Scope::Columns current;
  uint8_t before[Scope::width];
  // Some ESP32 SPI writers read ahead to the next 32-bit word.
  alignas(4) uint16_t line[Scope::width+2];
  bool valid=false;
public:
  static constexpr int graphTop=Meter::top+Meter::height;
  static constexpr int graphHeight=160-graphTop;
  static_assert(graphTop+graphHeight+1+Scope::rows==239,"Keep all waterfall rows");
  Meter meter;
  void invalidate() { valid=false; meter.invalidate(); }
  template<class TFT> void drawMeter(TFT &tft,const uint8_t *font,int theme,int unit,int32_t dial,uint32_t now) {
    meter.bind(font);
    meter.draw(tft,line,theme,unit,dial,now);
  }
  template<class TFT> void draw(TFT &tft,const Scope &s,bool water) {
    const int start=water ? graphTop : 181, h=water ? graphHeight : 39, w=Scope::width;
    const bool reuse=valid && current.height==h;
    bool full=!reuse;
    if (reuse) {
      memcpy(before,current.top,sizeof(before));
      const int mark=current.marker, l=current.left, r=current.right;
      const int theme=current.theme, scale=current.scale;
      s.layout(current,h);
      full=mark!=current.marker || l!=current.left || r!=current.right ||
           theme!=current.theme || scale!=current.scale;
    } else s.layout(current,h);
    const uint16_t bg=s.field(), cursor=s.pointer();
    tft.startWrite();
    if (full) {
      tft.setAddrWindow(1,start,w,water?h+1+Scope::rows:h);
      for(int y=0;y<h;++y) {
        s.graphRange(line,y,current,bg,cursor,0,w);
        tft.pushPixels(line,w);
      }
      if (water) {
        for(int x=0;x<w;++x) line[x]=s.divider();
        tft.pushPixels(line,w);
      }
    } else {
      // Include one adjacent column on each side in the damage estimate.
      // The joining segment can cross the boundary between two strips.
      for(int x=0;x<w;x+=32) {
        const int end=x+32<w?x+32:w;
        int high=h, low=-1;
        bool dirty=false;
        for(int i=x?x-1:0;i<(end<w?end+1:w);++i) {
          const int a=before[i], b=current.top[i];
          dirty|=a!=b;
          if (a<high) high=a;
          if (b<high) high=b;
          if (a>low) low=a;
          if (b>low) low=b;
        }
        if (!dirty) continue;
        if (!current.theme) low=h-1; // two-tone fill boundary also moves
        tft.setAddrWindow(1+x,start+high,end-x,low-high+1);
        for(int y=high;y<=low;++y) {
          s.graphRange(line,y,current,bg,cursor,x,end);
          tft.pushPixels(line+x,end-x);
        }
      }
      if (water) tft.setAddrWindow(1,start+h+1,w,Scope::rows);
    }
    if (water) {
      for(int age=0;age<Scope::rows;++age) {
        s.waterfall(line,age,0);
        tft.pushPixels(line,w);
      }
    }
    tft.endWrite();
    valid=true;
  }
};
}
