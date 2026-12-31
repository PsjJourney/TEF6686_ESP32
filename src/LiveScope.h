#pragma once
#include "IqSpectrum.h"
#include <string.h>
#include <new>

namespace LiveRF {

// An acquisition must deliver one contiguous block from before channel selection.
// centerHz is the RF frequency represented by DC, not necessarily the displayed dial.
// Use twice the sample rate so 42187.5 Hz is exact.
struct Block {
  int32_t dialHz, centerHz;
  uint32_t twiceRate;
  bool inverted, halfBlock;
  int16_t iq[2 * IqSpectrum::N];
};

class Scope {
public:
  static constexpr int width = 318, rows = 78, span = 40000;
  // Keep the complete 40 kHz window before any display zoom. 80 Hz
  // spacing is close to the padded DFT spacing at both oscillator rates.
  static constexpr int points = 501, pitch = span/(points-1);
  static constexpr int bins = IqSpectrum::detailBins;

  static constexpr uint16_t paper = 0xEFFF, ink = 0x2127;
  // DSP data and history are shared. Recolouring never resets the tuning.
  void style(int n, int side, int widthHz) {
    look = n >= 0 && n < 3 ? n : 0;
    if (paletteIndex!=look) loadPalette();
    sideband = side;
    filter = widthHz;
    const int w = widthHz <= 0 ? 0 : widthHz >= 2*shown() ? 2*width : (widthHz*(width-1)+shown()/2)/shown();
    first = cursor() - (side<0 ? w : side>0 ? 0 : w/2);
    last = first+w;
  }
  uint16_t field() const { return look==1 ? 0x0863 : look==2 ? 0x0842 : paper; }
  uint16_t pointer() const { return look==1 ? 0xF986 : look==2 ? 0x57FF : ink; }
  uint16_t divider() const { return look==1 ? 0x4DFD : look==2 ? 0xB451 : 0x1935; }
  int recordedRows() const { return count; }
  int shown() const { return span >> zoom; }
  int magnification() const { return 1 << zoom; }
  // Lock the cursor to the dial, including the 10/100 Hz steps where
  // the RF centre of the V102 stays put, then advances by 1 kHz.
  void setDialBias(int hz) {
    bias = hz;
    if (count) refresh();
  }
  int offset() const {
    if (bias==INT32_MIN) return 0;
    const int bound = shown()/8;
    return bias < -bound ? -bound : bias > bound ? bound : bias;
  }
  int32_t displayedDial() const { return dial; }
  // Project existing measurements immediately during tuning. No synthetic
  // capture, time step, FFT reset or change to the physical LO.
  bool panTo(int32_t hz) {
    if (!count || hz<0 || hz>350000000 || hz==dial) return false;
    dial=hz;
    refresh();
    return true;
  }
  int cursor() const { return ((shown()/2-offset())*(width-1)+shown()/2)/shown(); }
  void setZoom(unsigned n) {
    zoom = n & 3;
    if (count) refresh();
  }
  void nextZoom() { setZoom(zoom+1); }

  // Separate allocations keep the largest block smaller than the old
  // display, even with Wi-Fi on. A low-memory unit can use fewer rows.
  Scope() {
    loadPalette();
    for (int k=0;k<pages;++k) {
      history[k] = new (std::nothrow) Row[perPage]();
      if (!history[k]) break;
      capacity += perPage;
    }
  }
  ~Scope() { for (int k=0;k<pages;++k) delete[] history[k]; }
  Scope(const Scope&) = delete;
  Scope& operator=(const Scope&) = delete;
  int availableRows() const { return capacity; }
  bool valid() const { return count > 0; }

  bool push(const Block &block) {
    if (!capacity || block.twiceRate < 2 * span || block.twiceRate > 400000 ||
        block.centerHz < 0 || block.centerHz > 350000000 ||
        block.dialHz < 0 || block.dialHz > 350000000 ||
        abs(block.dialHz - block.centerHz) >= span/2) return false;
    uint8_t *spec = rawBins;
    transform.detail(block.iq, block.inverted, spec, block.halfBlock);
    // The V102 tap rolls off towards Nyquist. Estimate how much of that
    // response is present from robust inner and outer noise percentiles.
    // Never boost the edges beyond the measured envelope, even on a carrier.
    const bool domain = !count || sampleRate2 != block.twiceRate || reverse != block.inverted;
    const bool reset = domain || abs(center-block.centerHz) >= span;
    const float hzPerBin = float(block.twiceRate)/(2*bins);
    const float mid = floorAt(spec, hzPerBin, 0, 9000);
    const float rim = floorAt(spec, hzPerBin, 14000, 19500);
    float depth = clamp((mid-rim)/9.0f,0,1);
    depth = reset ? depth : depth * 0.1f + rolloff * 0.9f;
    rolloff = depth;
    // Use the wider, corrected lower percentile as reference. A single
    // bright station must not control the black point of the entire band.
    for (int i=0; i<bins; ++i) {
      float t = clamp((abs(i-bins/2)*hzPerBin-7300.0f)/12700.0f,0,1);
      int correction = int((8.0f*t+21.0f*t*t)*depth+0.5f);
      spec[i] = spec[i] == 1 ? 1 : int(clamp(spec[i]+correction,1,255));
    }
    // For Gaussian noise, mean power is 3.66 dB above the 35th percentile.
    const float floorDb = floorAt(spec,hzPerBin,0,17200) + 3.66f;
    if (reset) {
      origin = block.centerHz;
      peakDb = 7.6f;
    }
    // Keep the averaging grid tied to RF. Work in place in the direction
    // that reads each old column before overwriting it. Small tuning steps
    // accumulate against a common origin and never blur the retained bins.
    const int dx = reset ? 0 : grid(block.centerHz-origin)-grid(center-origin);
    if (!count) {
      baseDial=block.dialHz;
      if (bias==INT32_MIN) bias=block.centerHz-block.dialHz;
    }
    center = block.centerHz;
    dial = block.dialHz;
    reverse = block.inverted;
    sampleRate2 = block.twiceRate;
    head = (head+capacity-1)%capacity;
    if (count < capacity) ++count;
    Row &recent = row(0);
    recent.center = center;
    recent.delta = int16_t(dial-center);
    float high = reset ? 11.0f : 7.6f;
    for (int k=0; k<points; ++k) {
      const int x = dx < 0 ? points-1-k : k;
      const int prior = x+dx;
      const float bin = bins*0.5f + ((x-points/2)*pitch)/hzPerBin;
      const int a = int(bin) & (bins-1), b = (a+1) & (bins-1);
      const float db = (spec[a]+(spec[b]-spec[a])*(bin-int(bin)))*0.5f-floorDb;
      const float power = exp2f(db*0.33219281f);
      const float last = reset || prior < 0 || prior >= points ? 1.0f : average[prior];
      // Average quieter signals for longer. Respond fast to speech and
      // release strong peaks promptly when the transmission ends.
      const float attack = clamp((power-12.0f)*0.04f,0.0f,0.39f);
      const float rate = power > last ? 0.078f+attack : (last > 6.0f ? 0.48f : last > 2.5f && power < 0.5f ? 0.18f : 0.078f);
      const float retained = last > 10.0f*(1.0f+power) ? 10.0f*(1.0f+power) : last;
      const float nextPower = retained + (power-retained)*rate;
      average[x] = nextPower;
      const float level = log2f(nextPower)*3.0103f;
      if (level+1.3f > high) high = level+1.3f;
      const float detail = clamp(db-level,-4.0f,4.0f);
      const float mix = clamp((level-2.4f)*0.042f,0.01f,0.22f);
      // Retain a little of this block's fine texture below the trace.
      // profile is scratch until we map the graph in the next pass.
      profile[x] = uint8_t(clamp((db+3.0f)*2.0f,0,24));
      levels[x] = int16_t((level+mix*detail)*16.0f);
    }
    peakDb = high > peakDb ? high : 0.72f*peakDb+0.28f*high;
    // Compress the upper end independently of the first few dB above
    // noise so that one loud carrier cannot hide its weaker neighbours.
    const float hot = clamp(peakDb*0.41f,7.75f,10.0f);
    // The short decay follows the same RF grid as the power estimate.
    // Process in the safe direction so an old bin is used only once.
    for (int k=0;k<points;++k) {
      const int x=dx<0 ? points-1-k : k;
      const int prior=x+dx;
      const float level = levels[x]*(1.0f/16.0f);
      const float weak = clamp((level-0.55f)*0.22f,0.0f,1.0f);
      const float db = clamp(0.20f+0.35f*level,0.0f,0.5f)+clamp(level-0.75f,0,128)+weak*0.85f;
      float linear = db / (peakDb+0.4f);
      float gain = clamp((peakDb-6.5f)*0.023f,0.0f,0.26f);
      const int grain=profile[x];
      profile[x] = uint8_t(clamp(255.0f*(linear+gain*(weak-linear))+0.5f,0,255));
      // More dynamic range inside an occupied channel. Use energy on
      // BOTH sides only as gain, never as a replacement for this bin.
      int flanks=0;
      if (x>=6 && x+6<points) {
        for(int j=-6;j<=6;j+=3) if (j) {
          const int v=levels[x+j];
          flanks += v>48 ? 48 : v;
        }
      }
      const float support=clamp((flanks-78)*(1.0f/72.0f),0,1);
      const float localLevel=level+support*clamp(0.55f+level*0.65f,0,2.4f);
      const float intensity = clamp((localLevel-0.68f)*2.82f,0,8.46f) + clamp(localLevel-3.68f,0,128)*6.54f/(hot-3.68f);
      int target = int(clamp(intensity*16.0f+0.5f,0,240));
      const int past = (reset || prior<0 || prior>=points) ? 0 : trail[prior];
      if (target>past+32 && level<9.0f) target=past+32;
      // Fast attack. Prevent single-frame dropouts on weak carriers, but
      // let strong speech peaks release faster to keep their modulation.
      const int decay=past>104 ? 2 : past>34 ? 6 : 4;
      trail[x]=target>=past ? target : (decay*past+(8-decay)*target)>>3;
      const int sparkle=grain>=8 && level> -1.0f ? 1 : 0;
      const int code=(trail[x]+8)>>4;
      // A weak, recent measurement can tint the floor but cannot
      // become a green or red carrier on its own.
      const int color=code ? code : sparkle;
      uint8_t &v = recent.packed[x/2];
      if (x&1) v=(v&0xf0)|color;
      else v=(v&0x0f)|(color<<4);
    }

    refresh();
    return true;
  }

  int strength(int x) const { return trace[x]; }
  int shift(int age) const {
    if (age<0 || age>=count) return width;
    const int hz = row(age).center + row(age).delta - dial;
    if (hz >= shown()) return width;
    if (hz <= -shown()) return -width;
    return (hz*(width-1)+(hz<0 ? -shown()/2 : shown()/2))/shown();
  }

  // One measured frame per line. Each display pixel resolves its own
  // fractional RF coordinate, including the odd column during a pan.
  void waterfall(uint16_t *line, int age, uint16_t background) const {
    if (age<0 || age>=count) {
      for (int x=0;x<width;++x) line[x]=background;
      return;
    }
    const Row &r=row(age);
    const int start=startQ[age];
    for(int x=0;x<width;++x) {
      const int q=start+axis[x];
      if (unsigned(q)>unsigned(limitQ)) { line[x]=background; continue; }
      const int i=q>>8, f=q&255;
      const int a=r.code(i), b=i+1<points?r.code(i+1):a;
      // 4 fractional shades per bin. On the widest span, favour the
      // nearest peak so a narrow carrier survives downsampling.
      int value=(a<<8)+(b-a)*f;
      if (!zoom) {
        const int nearCode=f<128?a:b;
        if (value<(nearCode<<8)) value=(value+(nearCode<<8))>>1;
      }
      line[x]=palette[(value+32)>>6];
    }
  }

private:
  int paletteIndex=-1;
  uint16_t palette[61];
  uint8_t trail[points]={};
  void loadPalette() {
    static const uint16_t colors[3][16] = {{
      0x0000,0x0000,0x000F,0x001B,0x015F,0x035F,0x045F,0x053F,
      0x057F,0x05DF,0x07FA,0x4FE4,0xFFE0,0xFD00,0xFA60,0xF800
    },{
      0x0002,0x000D,0x013F,0x039F,0x05DF,0x07FC,0x07F0,0x27E5,
      0x47E2,0x87E0,0xCFE0,0xFFE0,0xFD80,0xFBE0,0xFA20,0xF800
    },{
      0x0802,0x280D,0x4815,0x681A,0x881D,0xB01B,0xD058,0xE8B4,
      0xF96F,0xFAEB,0xFC47,0xFE23,0xFFE4,0xFCE0,0xFA60,0xF800
    }};
    for (int i=0;i<60;++i) palette[i]=blend(colors[look][i>>2],colors[look][(i>>2)+1],i&3,4);
    palette[60]=colors[look][15];
    paletteIndex=look;
  }
public:
  struct Columns {
    uint8_t top[width], flags[width];
    int height, marker, left, right, theme, scale;
  };
  void layout(Columns &c, int h) const {
    c.height=h; c.marker=cursor(); c.left=first; c.right=last;
    c.theme=look; c.scale=zoom;
    const int divisions=zoom ? 10 : 8;
    for(int x=0;x<width;++x) {
      c.top[x]=h-1-(trace[x]*(h-2)+127)/255;
      const int d=abs(x-c.marker);
      const int tick=(d*divisions+158)/317;
      c.flags[x]=(d==(tick*317+divisions/2)/divisions ? 1:0) | (x>=first && x<last ? 2:0);
    }
  }
  // Off-device renderers may also request a single complete line.
  void graph(uint16_t *line, int y, int height, uint16_t bg, uint16_t cursorInk) const {
    Columns c;
    layout(c,height);
    graphRange(line,y,c,bg,cursorInk,0,width);
  }
  void graphRange(uint16_t *line,int y,const Columns &c,uint16_t bg,
                  uint16_t cursorInk,int begin,int end) const {
    const int height=c.height;
    const uint16_t edge = look==1 ? 0xCFFF : look==2 ? 0xFFE9 : 0x0013;
    const uint16_t darkFill = look==1 ? blend(0x2F9F,0x1029,y,height) : blend(0xFF20,0x3026,y,height);
    const uint16_t gridInk = look==1 ? 0x222A : 0x31A8;
    const uint16_t bandInk = look==1 ? 0x2210 : 0x41E7;
    const uint16_t tickInk = look==1 ? 0x64BB : 0x9C51;
    const uint16_t fill = blend(0x0018, 0x5B9F, y, height);
    const uint16_t base = blend(0x321F, 0xC71F, y, height);
    const int marker=c.marker;
    const uint16_t tint=blend(darkFill,edge,1,4);
    const bool horizontal=y==height/4 || y==height/2 || y==height*3/4;
    for(int x=begin;x<end;++x) {
      const int top=c.top[x];
      const int left=x?(c.top[x-1]+top)/2:top;
      const int right=x+1<width?(top+c.top[x+1])/2:top;
      uint16_t color=bg;
      if (look) {
        const bool grid=c.flags[x]&1, inside=c.flags[x]&2;
        if (inside) color = bandInk;
        if (grid || horizontal)
          color = inside ? tickInk : gridInk;
        if (y > top) color = inside ? tint : darkFill;
        if (grid && y>=height-4) color = tickInk;
      } else if (y > top) color = 3*(height-1-y) < height-1-top ? base : fill;
      if (y == top || (y > top ? y <= left || y <= right : y >= left || y >= right)) color = edge;
      if (x == marker) color = cursorInk;
      // Width badge: 40K / 20K / 10K / 5K. Occupies only the top-left.
      if (y<11 && x<24) color = badge(x,y,bg,color);
      line[x] = color;
    }
  }

private:
  static float clamp(float v,float lo,float hi) {
    return v < lo ? lo : v > hi ? hi : v;
  }
  static int grid(int32_t hz) {
    return (hz+(hz<0 ? -pitch/2 : pitch/2))/pitch;
  }
  uint16_t badge(int x,int y,uint16_t bg,uint16_t underlying) const {
    // 5 by 7 bitmap glyphs for the bandwidth in kHz.
    static const uint8_t glyph[][7]={
      {14,17,19,21,25,17,14},{4,12,4,4,4,4,14},{14,17,1,2,4,8,31},
      {2,6,10,18,31,2,2},{31,16,30,1,1,17,14},{17,18,20,24,20,18,17}};
    static const uint8_t digits[4][3]={{3,0,5},{2,0,5},{1,0,5},{4,5,0}};
    if (x<2 || x>=(zoom==3?17:24) || y<1) return underlying;
    int a=x-4;
    if (a>=0 && a/7<(zoom==3?2:3) && a%7<5 && y>=2 && y<9 &&
        (glyph[digits[zoom][a/7]][y-2] & (16>>(a%7))))
      return look==1?0x9F3F:look==2?0xFF11:0x0016;
    return bg;
  }
  static constexpr int limitQ=(points-1)*256;
  void refresh() {
    // Use one RF axis for the trace and ALL rows. Clip the distance
    // before multiplying to keep even jumps across bands in int32_t.
    const int anchor=dial+offset();
    const int far=span+2*pitch;
    const int dc=anchor-center;
    const int ref=limitQ/2 + ((dc>far ? far : dc< -far ? -far : dc)*256)/pitch;
    // Pan the waterfall on a single integer pixel lattice. Move the
    // origin by even spans so the math stays bounded across all bands.
    // Round after adding displacement to x, never after resampling.
    const int move=(dial-baseDial)%(2*shown());
    const int distance=move*(width-1);
    const int pixels=(distance+(distance<0 ? -shown()/2 : shown()/2))/shown();
    const int denom=(width-1)<<zoom;
    for (int age=0;age<count;++age) {
      int delta=anchor-row(age).center;
      if (delta>far) delta=far;
      if (delta< -far) delta= -far;
      const int q=(delta-move)*256;
      startQ[age]=limitQ/2+(q<0 ? q-pitch+1 : q)/pitch;
    }
    for(int x=0;x<width;++x) {
      const int at=(2*x-(width-1))*(limitQ/2);
      const int shifted=at+pixels*limitQ;
      axis[x]=(shifted<0 ? shifted-denom+1 : shifted)/denom;
      const int q=ref+at/denom;
      if (q<0 || q>limitQ) { trace[x]=0; continue; }
      const int i=q>>8, f=q&255;
      const int a=profile[i], b=i+1<points?profile[i+1]:a;
      trace[x]=uint8_t((a*(256-f)+b*f+128)>>8);
    }
    style(look,sideband,filter);
  }
  static float floorAt(const uint8_t *spec,float hzPerBin,int start,int end) {
    uint16_t hist[128] = {};
    int n=0;
    for (int k=0;k<bins;++k) {
      float hz = abs(k-bins/2)*hzPerBin;
      if (hz>=start && hz<end) { ++hist[spec[k]>>1]; ++n; }
    }
    float target = n*0.35f;
    for (int i=0;i<128;++i) {
      if (target<hist[i]) return i-0.25f+target/hist[i];
      target-=hist[i];
    }
    return 0;
  }
  static uint16_t blend(uint16_t a, uint16_t b, int t, int n) {
    int u = n-t;
    return (((a>>11)*u+(b>>11)*t)/n << 11) |
           ((((a>>5)&63)*u+((b>>5)&63)*t)/n << 5) | (((a&31)*u+(b&31)*t)/n);
  }
  struct Row {
    int32_t center;
    int16_t delta;
    uint8_t packed[(points+1)/2];
    int code(int i) const { return (i&1) ? packed[i/2]&15 : packed[i/2]>>4; }
  };
  int32_t baseDial=0, bias=INT32_MIN;
  static constexpr int pages=3, perPage=rows/pages;
  int capacity=0, zoom=0, filter=0, sideband=0;
  int32_t axis[width], startQ[rows];
  Row *history[pages]={};
  Row &row(int age) const {
    int n=(head+age)%capacity;
    return history[n/perPage][n%perPage];
  }
  int look = 0, first = 0, last = 0;
  IqSpectrum transform;
  uint8_t rawBins[bins];
  int32_t center = 0, dial = 0;
  int head = 0, count = 0;
  int32_t origin = 0;
  uint32_t sampleRate2 = 0;
  bool reverse = false;
  float rolloff = 0, peakDb = 7.6f;
  float average[points];
  uint8_t profile[points];
  int16_t levels[points];
  uint8_t trace[width] = {};

};
}
