#include <Preferences.h>
#include <new>
#include <WiFi.h>
#include "LiveInput.h"
#include "LiveCanvas.h"
#include "cw.h"
#include "MpxMeter.h"
#include "spectrum.h"
#include "audio.h"
#include <algorithm>
#include "constants.h"
#include "pins.h"
#include "audiocues.h"

// Spectrum view. The band is swept one point per loop pass: tune, wait for the tuner to settle,
// read the level, draw the column. Audio stays muted while a sweep runs. The plot of 292 x 59
// pixels takes the place of the S-meter and the modulation meter; the measurement strip below
// it shows the range, the level and the quality values, and the RDS fields stay where they
// are. Everything that normally draws in that area is held off through SpectrumCovers().
//
// Keys: BW sweeps again, long BW sweeps continuously, the encoder tunes, its push cycles the
// zoom, a long push toggles the peak hold, BAND changes the band (on short wave: the grid of
// metre bands), long BAND switches between the auto scale and the fixed 0 - 80 dBuV scale,
// MODE closes the view.
//
// A DX scan starts with one snapshot sweep and then fills the plot with its own readings: a
// grey mark for a memory channel, yellow where the scan found a signal, green where it
// confirmed a PI.
//
// BW + BAND on FM shows the spectrum of the MPX signal in the same plot: 0 to 78 kHz, with lines
// at 19, 38 and 57 kHz, or at 31.25 and 57 kHz on polar stereo. The scale is the deviation,
// 0 dB is 75 kHz, and the bottom follows the noise floor. The strip shows C/N, the deviation of
// the pilot and of RDS in kHz, and the MPX power after ITU-R BS.412: the power of the whole
// signal over the last 60 s against a sine of 19 kHz deviation (0 dBr).

bool spectrumvisible;

#define PLOT_LEFT      26                                                                       // First column of the plot
#define PLOT_COLUMNS   292
#define PLOT_TOP       102
#define PLOT_ROWS      59
#define LONG_PRESS     1000                                                                     // ms, same as the other long presses
#define LONG_TOUCH     700                                                                      // ms
#define SETTLE_FM      2                                                                        // ms between tuning and reading the level
#define READS_FM       4                                                                        // Readings of 2 ms to average: the modulation moves the level
#define SETTLE_AM      11

// Sweep range. Units are 10 kHz on FM and OIRT, 1 kHz on the AM bands.
struct Range {
  int lo, hi, step;
  int points() const { return (hi - lo + step - 1) / step + 1; }
  int freq(int i) const { int f = lo + i * step; return f > hi ? hi : f; }
  int column(int f) const { return hi == lo ? 0 : ((f - lo) * (PLOT_COLUMNS - 1) + (hi - lo) / 2) / (hi - lo); }
  int snap(int f, int stride, int origin) const {                                              // Nearest frequency on the tuning grid inside the range
    int a = origin + ((lo - origin + stride - 1) / stride) * stride;
    if (lo < origin) a = origin - ((origin - lo) / stride) * stride;
    if (a > hi) return f < lo ? lo : f > hi ? hi : f;
    if (f <= a) return a;
    int i = (f - a + stride / 2) / stride, last = (hi - a) / stride;
    return a + (i > last ? last : i) * stride;
  }
  void window(int center, int width, int stride) {                                             // Zoom: a window of the given width around a frequency
    if (hi - lo > width) {
      int a = center - width / 2;
      if (a < lo) a = lo;
      if (a > hi - width) a = hi - width;
      lo = a;
      hi = a + width;
    }
    step = stride;
  }
};

static uint16_t blend565(uint16_t a, uint16_t b, int t, int n) {
  const int u = n - t;
  return (((((a >> 11) * u + (b >> 11) * t) + n / 2) / n) << 11) |
         (((((a >> 5 & 63) * u + (b >> 5 & 63) * t) + n / 2) / n) << 5) |
         (((a & 31) * u + (b & 31) * t + n / 2) / n);
}

// Colour of a pixel at a given height, blue at the bottom through green and yellow to red at
// the top. Absolute, so a weak station is blue and a strong one red in every theme.
static uint16_t SpectrumInk(int y) {
  const uint16_t stops[] = {0x015e, 0x04df, 0x068b, 0x2e60, 0xe720, 0xfd00, 0xf900};
  const int at[] = {0, 5, 11, 17, 25, 31, 38};
  for (int i = 1; i < 7; i++) if (y <= at[i]) return blend565(stops[i - 1], stops[i], y - at[i - 1], at[i] - at[i - 1]);
  return stops[6];
}

static bool OnFM() { return band < BAND_GAP; }

static int Current() {
  return band == BAND_FM ? frequency : band == BAND_OIRT ? frequency_OIRT : frequency_AM;
}

static void TuneRaw(int f, bool scan = false) {
  if (OnFM()) radio.SetFreq(f); else radio.SetFreqAM(f, scan);
}

static Range Limits(int zoom) {
  Range r;
  int f = Current();
  if (band == BAND_FM) r = {int(LowEdgeSet) * 10, int(HighEdgeSet) * 10, 10};
  else if (band == BAND_OIRT) r = {int(LowEdgeOIRTSet), int(HighEdgeOIRTSet), 5};
  else if (band == BAND_LW) r = {int(LWLowEdgeSet), int(LWHighEdgeSet), 9};
  else if (band == BAND_MW) r = {int(MWLowEdgeSet), int(MWHighEdgeSet), lwmwstepsize ? 10 : 9};
  else {
    int i = SWIndex(f);
    if (i >= 0) r = {swbands[i].lo, swbands[i].hi, 5};
    else {
      r = {int(SWLowEdgeSet), int(SWHighEdgeSet), 5};
      r.window(f, 1000, 5);
    }
  }
  if (zoom) {
    int w = OnFM() ? (zoom == 1 ? 1000 : zoom == 2 ? 400 : 200) : (zoom == 1 ? 200 : zoom == 2 ? 100 : 50);
    r.window(f, w, OnFM() ? (zoom == 1 ? 5 : zoom == 2 ? 2 : 1) : 1);
  }
  return r;
}

static String Label(int f) {
  return OnFM() ? String(f / 100.0 + (band == BAND_FM ? ConverterSet : 0), 2) : String(f);
}

static String BandName() {
  if (band == BAND_SW) {
    int i = SWIndex(Current());
    return i < 0 ? String(textUI(359)) : String(swbands[i].meters) + "m";
  }
  return band == BAND_FM ? "FM" : band == BAND_OIRT ? "OIRT" : band == BAND_LW ? "LW" : "MW";
}

static int DialStep() {                                                                         // Encoder step in the units of the band, like the main screen
  static const int steps[] = {1, 1, 10, 100, 1000};
  if (stepsize && stepsize < 5) return steps[stepsize];
  if (band == BAND_FM) return fmdefaultstepsize == 0 ? 5 : fmdefaultstepsize == 2 ? 20 : 10;
  if (band == BAND_OIRT) return 3;
  return band == BAND_SW ? 5 : lwmwstepsize ? 10 : 9;
}

// Level in 0.1 dBuV to a bin height of 1..201 on a 0.4 dB scale; 0 marks a missing sample.
static uint8_t Height(int db) {
  int value = unit == 1 ? db + 109 : unit == 2 ? db - 1088 + 1100 : db;
  return 1 + (constrain(value, 0, 800) + 2) / 4;
}

static void Print(const String &s, int x, int y, int color) {
  tftPrint(ACENTER, s, x, y, color, BackgroundColor, 16);
}

enum SpectrumKey { KEY_NONE, KEY_BACK, KEY_BAND, KEY_HOLDBAND, KEY_WIDTH, KEY_HOLDWIDTH, KEY_CLICK, KEY_HOLDCLICK, KEY_GRID, KEY_PREV, KEY_NEXT };

extern byte TEF;
extern LiveRF::Input *LiveReceiver();
extern unsigned LiveFrames();
extern int LiveError();
extern uint32_t LivePointers();
extern bool BWtune, freqkeypadtune, freqBandPicker, screensavertriggered, setupmode;
extern byte &Demod();
extern bool FMTuned();
extern bool FineActive();
extern bool AirHundredHz();
extern bool seek;
extern bool wifi;
extern byte LiveLook;
extern void CycleLivePalette();
extern const char *BWLabelAM(byte filter);
extern bool LiveEncoderTune(bool expanded);
extern void TuneUp();
extern void TuneDown();
extern void RestoreScopeMeters();
extern const uint8_t *LiveMeterFont();
extern int16_t SAvg;
extern void RestoreScopeLabels();

namespace {
using LiveRF::Scope;
struct LiveDisplay {
  Scope plot;
  LiveRF::Block block;
  LiveRF::Canvas canvas;
  bool deferred=false, pendingPaint=false;
  unsigned pans=0, paints=0;
  uint32_t lastPaint=0, paintUs=0, readUs=0, accumulated=0;
};
LiveRF::Input *inputRF;
LiveDisplay *view;
bool waterfall, liveOpen;
byte liveBand, liveMode;
int32_t lastOffset;
uint32_t lastFrame;
bool stalled;
bool rejectedBlock;

// A capture error belongs to the receiver. A missing or rejected block
// is a separate display fault. Never report a successful capture as I/Q 0.
int LiveDisplayError() {
  const int code = LiveError();
  return code ? code : stalled ? (rejectedBlock ? 15 : 14) : 0;
}

String LiveMessage() {
  const int code = LiveDisplayError();
  if (code == 16) return "V205: IF rings unavailable";
  if (code == 17) return "V205: data read error";
  if (code == 18) return "V205: AGC slot busy";
  if (code == 19) return "V205: capture rate";
  if (code == 15) return "I/Q frame rejected";
  if (code == 14) return "I/Q timeout";
  return code ? String("I/Q  ") + code : String("I/Q unavailable");
}

int32_t DialHz() {
  const int32_t hz = Current() * 1000;
  if (FineActive() || AirHundredHz()) return hz + 10 * radio.fine;
  if (band == BAND_AIR && Demod() == DEMOD_AM) {
    const int part = Current() % 25;
    return hz + (part == 8 ? 300 : part == 17 ? -300 : 0);
  }
  return hz;
}

void ClearLive(const String &msg) {
  if (view) view->canvas.invalidate();
  int y = waterfall ? 101 : 181;
  tft.fillRect(1, y, 318, 239 - y, BackgroundColor);
  if (msg.length()) Print(msg, 160, (y+239)/2 - 8, PrimaryColor);
  lastOffset = INT32_MIN;
}

String OffsetLabel(int hz) {
  return String(hz > 0 ? "+" : "") + String(hz / 1000.0f, (hz%100 == 0) ? 1 : (hz%10 == 0 ? 2 : 3)) + "k";
}

void PaintLive() {
  Scope &scope = view->plot;
  const uint32_t startUs=micros();
  const int direction = liveMode == DEMOD_LSB ? -1 : liveMode == DEMOD_USB ? 1 : 0;
  int widthHz = 0;
  if (LiveLook && (direction || liveMode == DEMOD_AM))
    widthHz = int(strtof(BWLabelAM(BWset), nullptr)*1000.0f+0.5f);
  scope.style(LiveLook,direction,widthHz);
  view->canvas.draw(tft,scope,waterfall);
  ++view->paints;
  view->paintUs=micros()-startUs;
  const int offset = scope.offset();
  if (!waterfall && lastOffset != offset) {
    tft.fillRect(1, 220, 318, 19, scope.field());
    tftPrint(ALEFT, OffsetLabel(offset-scope.shown()/2), 4, 221, LiveLook ? PrimaryColor : Scope::ink, scope.field(), 16);
    tftPrint(ARIGHT, OffsetLabel(offset+scope.shown()/2), 316, 221, LiveLook ? PrimaryColor : Scope::ink, scope.field(), 16);
    tftPrint(ACENTER, "0", 1 + scope.cursor(), 221, LiveLook ? PrimaryColor : Scope::ink, scope.field(), 16);
  }
  lastOffset = offset;
  view->lastPaint=millis();
}

bool Eligible() {
  return !AudioWanted() && (TEF == 102 || TEF == 205) && band > BAND_GAP && band <= BAND_AIR && !FMTuned()
     && !screenmute && !advancedRDS && !afscreen && !rdsstatscreen && !menu && !BWtune
     && !freqkeypadtune && !freqBandPicker && !freq_in && !scandxmode && !XDRScan
     && !memorystore && !seek && !batteryWarningActive && !setupmode;
}

void LiveStart() {
  if (!inputRF) inputRF = LiveReceiver();
  liveOpen = true;
  waterfall = stalled = rejectedBlock = false;
  liveBand = band;
  liveMode = Demod();
  lastFrame = millis();
  if (!inputRF) { ClearLive("I/Q unavailable"); return; }
  view = new (std::nothrow) LiveDisplay;
  if (!view || !view->plot.availableRows()) {
    delete view;
    view = nullptr;
    ClearLive("Low RAM");
    return;
  }
  // Use the middle of the tuner's 2..3 kHz SSB offset range. Fine
  // clicks now move both panels continuously across hardware LO steps.
  if (liveMode==DEMOD_LSB || liveMode==DEMOD_USB)
    view->plot.setDialBias(liveMode==DEMOD_LSB ? -2500 : 2500);
  else if (liveMode==DEMOD_AM) view->plot.setDialBias(0);
  view->plot.setZoom(0);  // Fixed full 40 kHz on the graph and waterfall.
  if (!inputRF->begin(TEF, liveBand, liveMode)) {
    delete view;
    view = nullptr;
    ClearLive(LiveMessage());
    return;
  }
  ClearLive("");
}

void LiveEnd(bool restore) {
  if (view) {
    inputRF->end();
    delete view;
    view = nullptr;
  }
  liveOpen = false;
  if (restore && !screenmute) {
    if (waterfall) RestoreScopeMeters();
    RestoreScopeLabels();
  }
  waterfall = false;
}

void LiveStep() {
  if (!view) return;
  // Give the regular input handler one pass for any pending clicks.
  // A continuous turn may not starve the receiver or the display.
  if (rotary && !view->deferred) { view->deferred=true; return; }
  view->deferred=false;
  const int32_t dial = DialHz();
  Scope &plot=view->plot;
  const bool pending=view->pendingPaint;
  view->pendingPaint=false;
  const uint32_t now=millis();
  // Reproject between measurements on both screens. Limit the time
  // spent on previews, not the number of clicks in a capture interval.
  if (!stalled && plot.valid() && (pending || now-lastFrame<55)) {
    const int delta=abs(dial-plot.displayedDial());
    const bool overlaps=abs(dial+plot.offset()-view->block.centerHz)<(Scope::span+plot.shown())/2;
    const bool due=now-view->lastPaint>=6 && delta>=plot.shown()/(2*Scope::width);
    if (overlaps && delta && (pending || due) && plot.panTo(dial)) {
      ++view->pans;
      PaintLive();
      return;
    }
  }
  if (pending && view->block.dialHz==dial) {
    PaintLive();
    return;
  }
  const uint32_t started=micros();
  const bool ready=inputRF->poll(dial,view->block);
  const uint32_t elapsed=micros()-started;
  if (elapsed>=100) view->accumulated+=elapsed;
  if (ready) {
    view->readUs=view->accumulated;
    view->accumulated=0;
  }
  if (ready) rejectedBlock = view->block.dialHz!=dial || !plot.push(view->block);
  if (ready && !rejectedBlock) {
    lastFrame = millis();
    stalled = false;
    // A detent can arrive during the I2C transfer. Use the captured
    // row, but wait for the updated dial before sending it to the TFT.
    if (rotary) view->pendingPaint=true;
    else PaintLive();
  } else if (!stalled && millis() - lastFrame > 750) {
    stalled = true;
    ClearLive(LiveMessage());
  }
}

void LiveKeys(SpectrumKey k) {
  if ((k == KEY_CLICK || k == KEY_GRID) && waterfall) {
    if (keylock) return;
    if (tunemode != TUNE_MAN) { tunemode = TUNE_MAN; ShowTuneMode(); }
    SelectDialStep(k == KEY_GRID);
    return;
  }
  if (k == KEY_WIDTH && waterfall) {
    CycleLivePalette();
    if (view) view->canvas.invalidate();
    lastOffset = INT32_MIN;
    if (view && !stalled && view->plot.valid()) PaintLive();
    else ClearLive("Waiting for I/Q");
    return;
  }
  if (k == KEY_BAND || k == KEY_HOLDBAND) {
    waterfall = !waterfall;
    if (!waterfall) RestoreScopeMeters();
    ClearLive(!inputRF ? "I/Q unavailable" : !view ? "I/Q inactive" : stalled ? "Waiting for I/Q" : "");
    if (view && !stalled && view->plot.valid() && view->block.dialHz == DialHz()) PaintLive();
  } else if (k == KEY_PREV || k == KEY_NEXT) {
    if (tunemode != TUNE_MAN) { tunemode = TUNE_MAN; ShowTuneMode(); }
    if (k == KEY_NEXT) TuneUp(); else TuneDown();
    if (band == BAND_SW) DivdeSWMIBand();
    ShowFreq(0);
    store = true;
    if (XDRGTKUSB || XDRGTKTCP) AnnounceFreq();
  }
}
} // namespace

void LiveRF::attach(LiveRF::Input *source) {
  if (!liveOpen) inputRF = source;
}

// Use the normal AM status read. A failed I2C transfer must not be
// displayed as 0.0 dBµV, and a pan must not count as a new measurement.
void LiveSignalSample(int16_t level) {
  if (!liveOpen || !view || liveBand!=band || liveMode!=Demod()) return;
  auto &meter=view->canvas.meter;
  const uint32_t now=millis();
  const int32_t hz=DialHz();
  meter.sample(level,hz,now);
  // ShowSignalLevel() is skipped while expanded. Keep its accumulator
  // current so the normal meter resumes at the right level on MODE.
  if (waterfall) {
    const int fresh=meter.level(now,hz);
    if (fresh!=LiveRF::Meter::missing) SAvg=int16_t(10*fresh);
  }
}

bool SpectrumLive() { return liveOpen || (!spectrumvisible && Eligible()); }

void LiveStatus(bool samples) {
  Serial.printf("@RF " VERSION " tef=%u band=%u kHz=%u mode=%u active=%u waterfall=%u frames=%u error=%d",
                TEF,band,frequency_AM,band>BAND_GAP?Demod():255,liveOpen,waterfall,LiveFrames(),LiveDisplayError());
  Serial.printf(" wifi=%u conn=%d", wifi ? 1u : 0u, (int)WiFi.status());
  if (TEF == 205) Serial.printf(" rings=%08lx", (unsigned long)LivePointers());
  if (view && view->plot.valid()) {
    Serial.printf(" center=%ld hz2=%u sign=%d",long(view->block.centerHz),view->block.twiceRate,view->block.inverted?-1:1);
    Serial.printf(" rows=%d dialHz=%ld style=%u span=%d capacity=%d",view->plot.recordedRows(),long(view->block.dialHz),LiveLook,view->plot.shown(),view->plot.availableRows());
    Serial.printf(" viewHz=%ld pans=%u",long(view->plot.displayedDial()),view->pans);
    Serial.printf(" paints=%u drawUs=%lu readUs=%lu",view->paints,
                  (unsigned long)view->paintUs,(unsigned long)view->readUs);
    Serial.printf(" level10=%d unit=%u meter10=%d",view->canvas.meter.level(millis(),DialHz()),
                  unit,waterfall?view->canvas.meter.shown():LiveRF::Meter::missing);
    if (samples) {
      Serial.print(" iq=");
      for (int i=0; i<256; ++i) Serial.printf("%04x",uint16_t(view->block.iq[i]));
    }
  }
  Serial.println();
}

bool SpectrumCovers() {
  return spectrumvisible && (!liveOpen || waterfall);
}

static Range range;
static uint8_t level[PLOT_COLUMNS], peak[PLOT_COLUMNS], marks[PLOT_COLUMNS];
static int zoom, point, painted = -1;
static bool running, continuous, hold, waiting, autoscale = true;
static int scaleLo = 1, scaleHi = 201;                                                          // Bin heights at the bottom and the top of the plot
static bool dxView, hidden;                                                                     // The plot shows DX scan results; it was hidden with MODE during the scan
static unsigned long started;
static int oldCursor = -10, drawnFreq = -1, drawnBand = -1;
static bool ptyPage;
static bool mpx, mpxValues;                                                                     // The MPX spectrum is in the plot; the strip shows the quality values
static int mpxRange = 60;                                                                       // dB from the top of the plot (75 kHz deviation) to the bottom
static float pilotKHz, rdsKHz, mpxPower;
static int dbrTrim = 0;
static bool dbrReady = false;
static uint32_t dbrLast = 0;
static void loadTrim(){
  Preferences pref;
  dbrTrim=0;
  if(pref.begin("mpxmeter",true)){
    int value=pref.getInt("trim",0);
    if(value>=-300 && value<=300) dbrTrim=value;
    pref.end();
  }
}
void DbrCommand(String line){
  line.trim();
  if(line=="@DBR INFO"){
    if(!mpx) loadTrim();
    bool valid=mpx && dbrReady && millis()-dbrLast<500 && isfinite(mpxPower);
    Serial.printf("@DBR %d %d %.3f\n",dbrTrim,int(valid),valid?mpxPower:0.0f);
    return;
  }
  if(line.startsWith("@DBR SET ")){
    String param=line.substring(9);
    long v=param.toInt();
    if(v>=-300 && v<=300 && param==String(v)){
      Preferences pref;
      if(pref.begin("mpxmeter",false)){
        bool ok=pref.putInt("trim",v)==sizeof(int32_t);
        pref.end();
        if(ok){dbrTrim=v;Serial.println("@DBR OK");return;}
      }
    }
  }
  Serial.println("@DBR ERROR");
}
static bool mpxFull;                                                                            // Draw every row of the MPX plot once, over what is there
static bool polarView;                                                                          // Polar stereo: the lines and the pilot value at 31.25 kHz
static unsigned long lastInfo;
static String previousInfo;
extern mem presets[];

// The frequency scale of the MPX plot, in the measurement strip
// The cursor and tick labels use the same coordinates as the trace.
static uint32_t scaNotice=0,scaCheckAt=0;
static bool scaPanel=false;
static int mpxPage=0;
static bool fixedMpx=false;
static const int lowerHz[]={0,54000,63000}, upperHz[]={78000,78000,71000};
static int mpxX(int hz){
  int span=upperHz[mpxPage]-lowerHz[mpxPage];
  return ((hz-lowerHz[mpxPage])*(PLOT_COLUMNS-1)+span/2)/span;
}
static void MpxScale() {
  TFT_eSprite &row=FullLineSprite;
  uint8_t datum=row.getTextDatum();
  row.fillSprite(BackgroundColor);
  row.setTextDatum(TL_DATUM);
  row.setTextColor(PrimaryColor,PrimaryColorSmooth,false);
  auto tag=[&](int hz,const char *label){
    int w=row.textWidth(label);
    row.drawString(label,constrain(PLOT_LEFT-6+mpxX(hz)-w/2,0,308-w),2);
  };
  if(mpxPage==0){
    tag(0,"0");
    if(polarView)tag(31250,"31.25");
    else {tag(19000,"19");tag(38000,"38");}
    tag(57000,"57");tag(78000,"78");
  } else if(mpxPage==1) {
    tag(57000,"57");tag(71250,"71.25");tag(76000,"76");
    row.drawString("kHz",90,2);
  } else {
    tag(63000,"63");tag(65000,"65");tag(69000,"69");tag(71000,"71");
    row.setTextColor(ActiveColor,ActiveColorSmooth,false);
    row.drawString("66.5",PLOT_LEFT-6+mpxX(66500)-row.textWidth("66.5"),2);
  }
  row.setTextColor(0xFD64,BackgroundColor,false);
  if(mpxPage==2)row.drawString("67",PLOT_LEFT-6+mpxX(67000),2);
  else tag(67000,"67");
  if(hold)row.fillTriangle(2,4,2,14,9,9,ActiveColor);
  row.setTextDatum(datum);
  row.pushSprite(6,161);
}

// The measurement strip: range limits, level, and the quality values or the PTY. It is the
// same 308 x 19 sprite the radiotext uses, which repaints it from scratch.
static void InfoRow(bool force) {
  if(mpx && (radio.scaLive() || (scaNotice && (int32_t)(scaNotice-millis())>0))) {
    if(!force && millis()-lastInfo<200)return;
    lastInfo=millis();
    TFT_eSprite &line=FullLineSprite;
    uint8_t datum=line.getTextDatum();
    line.fillSprite(BackgroundColor);
    line.setTextDatum(TL_DATUM);
    line.setTextColor(ActiveColor,ActiveColorSmooth,false);
    if(radio.scaLive()){
      const int db=radio.scaVolume();
      line.drawString(String("VOL ")+(db>0?"+":"")+String(db)+" dB    BW +   BAND -",1,2);
    }
    else if(scaError==3 && scaFault[0])line.drawString(String("SCA ")+scaFault,1,2);
    else line.drawString(String("SCA 67   E")+String(int(scaError))+"    FM",4,2);
    line.setTextDatum(datum);
    line.pushSprite(6,161);
    previousInfo="";
    return;
  }

  if (mpx && !mpxValues) {
    if (force) MpxScale();
    return;
  }
  if (!force && millis() - lastInfo < 200) return;
  lastInfo = millis();
  int v = unit == 1 ? (SStatus * 100 + 10875) / 100 : unit == 2 ? SStatus - 1088 : SStatus;
  String levelText = running ? "..." : String(v / 10.0, 1) + " " + String(unitString[unit]);
  if (mpx) {
    float db = mpxPower + dbrTrim*0.01f;
    if (fabsf(db)<0.05f) db=0;
    levelText = !isfinite(db) || millis()-dbrLast>500 ? String("--") :
      String(dbrReady ? (db>=0 ? "+" : "") : "~") + String(db,1) + " dBr";
  }
  String cn = tuned && CN ? String(int(CN)) : String("--");
  String us = String(constrain(map(US, 0, 1000, 0, 99), 0, 99)) + "%";
  String mp = String(constrain(map(MP, 0, 1000, 0, 99), 0, 99)) + "%";
  if (mpx) {                                                                                    // Pilot and RDS in kHz deviation instead
    us = String(pilotKHz, 1);
    mp = String(rdsKHz, 1) + " kHz";
  }
  const char *usName = "US", *mpName = "MP";
  String detail = ptyPage ? String("PTY ") + (PTYold.length() ? PTYold : String("--")) : "CN " + cn + "  " + usName + " " + us + "  " + mpName + " " + mp;
  const String pilotName = polarView ? "Sub" : "Pilot";                                       // Polar stereo has a subcarrier, not a pilot
  if (mpx) detail = "CN " + cn + " dB  " + pilotName + " " + us + "  RDS " + mp;
  if (!OnFM()) detail = BandName() + "  CN " + cn + " dB";
  if (running) detail = continuous ? "AUTO" : "";
  bool dim = OnFM() && ptyPage && (!RDSstatus || dropout);
  String key = levelText + detail + (dim ? "-" : "+");
  if (!force && key == previousInfo) return;
  previousInfo = key;

  TFT_eSprite &row = FullLineSprite;
  uint8_t datum = row.getTextDatum();
  row.fillSprite(BackgroundColor);
  row.setTextDatum(TL_DATUM);
  row.setTextColor(PrimaryColor, PrimaryColorSmooth, false);
  String lowest = mpx ? String("MPX") : Label(range.lo), highest = mpx ? String() : Label(range.hi);
  int left = row.drawString(lowest, 0, 2) + 5;
  int right = 308 - row.textWidth(highest) - 4;
  row.drawString(highest, right + 4, 2);
  row.setTextColor(ActiveColor, ActiveColorSmooth, false);
  int start = left + row.drawString(levelText, left, 2) + 5;
  if (hold) row.fillTriangle(left - 5, 2, left - 5, 7, left - 1, 4, ActiveColor);
  if (continuous) row.fillCircle(right + 1, 9, 2, SignificantColor);
  if (OnFM() && !ptyPage && !running && row.textWidth(detail) > right - start) detail = mpx ? "CN " + cn + " dB " + pilotName + " " + us + " RDS " + mp : "CN" + cn + " " + usName + us + " " + mpName + mp;
  if (OnFM() && !ptyPage && !running && row.textWidth(detail) > right - start) detail = mpx ? "CN" + cn + "dB " + pilotName + us + " RDS" + mp : "CN " + cn + "  MP " + mp;
  if (OnFM() && ptyPage) row.setTextColor(dim ? RDSDropoutColor : RDSColor, dim ? RDSDropoutColorSmooth : RDSColorSmooth, false);
  if (start < right) {
    row.setViewport(start, 0, right - start, 19, false);
    int x = start + max(0, (right - start - row.textWidth(detail)) / 2);
    if (OnFM() && !ptyPage && !running) {                                                      // Values in the primary colour, labels and units in the active colour
      for (unsigned int i = 0; i < detail.length();) {
        auto digit = [&](unsigned int k) { return isDigit(detail[k]) || (detail[k] == '.' && k + 1 < detail.length() && isDigit(detail[k + 1])); };
        bool number = digit(i);
        unsigned int j = i + 1;
        while (j < detail.length() && digit(j) == number) ++j;
        row.setTextColor(number ? PrimaryColor : ActiveColor, number ? PrimaryColorSmooth : ActiveColorSmooth, false);
        x += row.drawString(detail.substring(i, j), x, 2);
        i = j;
      }
    } else {
      row.drawString(detail, x, 2);
    }
    row.resetViewport();
  }
  row.setTextDatum(datum);
  row.pushSprite(6, 161);
}

// Auto scale: the lowest and the highest reading of the sweep set the bottom and the top of the
// plot, with at least 10 dB between them so an empty band does not blow up its noise.
static void Scale() {
  scaleLo = 1;
  scaleHi = 201;
  if (!autoscale) return;
  int lo = 201, hi = 1;
  for (int x = 0; x < PLOT_COLUMNS; x++) {
    if (!level[x]) continue;
    lo = min(lo, int(level[x]));
    hi = max(hi, int(level[x]));
  }
  if (hi <= lo) return;
  if (hi - lo < 25) {
    lo = constrain((lo + hi) / 2 - 12, 1, 201 - 25);
    hi = lo + 25;
  }
  scaleLo = lo;
  scaleHi = hi;
}

// Bin height 1..201 to a pixel row on the plot, 0 stays 0 (no sample).
static int Row(int h) {
  if (!h) return 0;
  const int rows = PLOT_ROWS;
  if (!autoscale || mpx) return 1 + ((h - 1) * (rows - 1) + 100) / 200;
  return constrain(1 + ((h - scaleLo) * (rows - 1) + (scaleHi - scaleLo) / 2) / (scaleHi - scaleLo), 1, rows);
}

static void ScaleLabel(int i);

// Grid and scale around the plot. The labels of the auto scale are in the active colour.
static void Axes() {
  tft.fillRect(1, 101, 318, 79, BackgroundColor);
  for (int i = 0; i < 5; i++) {
    int y = PLOT_TOP + (i * 58 + 2) / 4;
    for (int x = PLOT_LEFT; x <= 317; x += 3) tft.drawPixel(x, y, GreyoutColor);
    if (i % 2 == 0) ScaleLabel(i);
  }
  InfoRow(true);
}

// The dB value at the left of grid line i
static void ScaleLabel(int i) {
  int value;
  if (mpx) {
    value = -mpxRange * i / 4;
  } else if (autoscale) {
    int h = scaleHi - (scaleHi - scaleLo) * i / 4;                                              // Height to dB: 0.4 dB a step
    value = ((h - 1) * 4 + 5) / 10 + (unit == 2 ? -110 : 0);
  } else {
    value = (unit == 2 ? -30 : 80) - 20 * i;
  }
  tftPrint(ARIGHT, String(value), 24, 101 + 11 * i, autoscale && !mpx ? ActiveColor : SecondaryColor, autoscale && !mpx ? ActiveColorSmooth : SecondaryColorSmooth, 16);
}

// MPX: the height in eighths of a row, so the top row can be partly filled
static int Eighths(uint8_t h) {
  return h ? 8 + (h - 1) * (PLOT_ROWS - 1) * 8 / 200 : 0;
}

// MPX: the row with the top of a column in it, -1 when it is empty
static int TopRow(int e) {
  return e ? (e - 1) / 8 : -1;
}

// MPX: the outline of a column, its top row and the step to the column on its left, so the line is closed
static void Outline(int top, int left, int &low, int &high) {
  low = max(0, min(top, left + 1));
  high = max(top, left - 1);
}

// One pixel column: the gradient up to the level, the grid dots, the peak hold line, the DX
// scan mark and the cursor of the tuned frequency (three columns wide, blended towards white).
// Only the rows from bottom up to top, counted from the bottom of the plot.
static void Pixels(int x, int cursor, uint16_t *pixels, int stride, int bottom = 0, int top = PLOT_ROWS) {
  const int rows = PLOT_ROWS;
  static uint16_t ink[PLOT_ROWS];                                                               // The gradient, calculated once
  if (!ink[0]) for (int y = 0; y < rows; y++) ink[y] = SpectrumInk((y * 38 + (rows - 1) / 2) / (rows - 1));
  const int h = Row(level[x]), distance = abs(x - cursor);
  const int peakY = Row(peak[x]), markY = min(rows - 3, h);
  const bool third=x%3==0, tens=!mpx && x%32==0;
  const bool sca=mpx && x==mpxX(67000);
  const bool pilot=mpx && (x==mpxX(57000) ||
    (!mpxPage && (polarView ? x==mpxX(31250) : (x==mpxX(19000)||x==mpxX(38000)))) ||
    (mpxPage && (x==mpxX(66500)||x==mpxX(71250)||x==mpxX(76000))));
  static uint16_t fill[PLOT_ROWS];
  if(mpx && !fill[0]) for(int i=0;i<rows;i++)
    fill[i]=i<32 ? blend565(0x0029,0x141F,i,32) : blend565(0x141F,0xAEDC,i-32,26);
  const int eighths = mpx ? Eighths(level[x]) : 0;
  int outlineLow = 0, outlineHigh = -1;
  if (mpx) Outline(TopRow(eighths), x ? TopRow(Eighths(level[x - 1])) : -1, outlineLow, outlineHigh);
  for (int y = bottom; y < top; y++) {
    const int d = rows - 1 - y;
    const bool dot = (third && (d == 0 || d == 15 || d == 29 || d == 44 || d == 58)) || (tens && d % 3 == 0);
    uint16_t color;
    if (mpx) {                                                                                  // One colour, the top row blended in
      const int part = constrain(eighths - y * 8, 0, 8);
      const uint16_t base=dot?0x29EB:0x0003;
      color=blend565(base,fill[y],part,8);
      if((pilot||sca) && d%4<2) color=blend565(color,sca?0xFD64:0x6E7F,3,4);
      if(y>=outlineLow && y<=outlineHigh) color=0xffff;
    } else if (y < h) {
      color = ink[y];
      if (dot) color = blend565(color, GreyoutColor, 1, 6);
    } else {
      color = dot ? GreyoutColor : BackgroundColor;
    }
    if (hold && peakY > h && y == peakY - 1) color = mpx ? 0xFFE0 : ActiveColor;
    if (dxView && marks[x] && y >= markY && y < markY + 3) color = marks[x] == 3 ? Green : marks[x] == 2 ? Yellow : PureGrey;
    if (distance <= 1) color = blend565(color, 0xffff, distance ? 1 : 2, 5);
    pixels[d * stride] = color;
  }
}

static void Column(int x, int cursor = -10) {
  uint16_t pixels[PLOT_ROWS];
  Pixels(x, cursor, pixels, 1);
  tft.pushImage(PLOT_LEFT + x, PLOT_TOP, 1, PLOT_ROWS, pixels);
}

static void Cursor(bool full = false) {
  int f = Current(), now = f >= range.lo && f <= range.hi ? range.column(f) : -10;
  if (full) {
    for (int x = 0; x < PLOT_COLUMNS; x++) Column(x, now);
  } else if (now != oldCursor) {
    for (int c : {oldCursor, now}) for (int x = c - 1; x <= c + 1; x++) if (x >= 0 && x < PLOT_COLUMNS) Column(x, now);
  }
  oldCursor = now;
  drawnFreq = f;
  drawnBand = band;
}

static void Plot() {
  Axes();
  if (mpx) for (int x = 0; x < PLOT_COLUMNS; x++) Column(x);
  else Cursor(true);
}

// An empty plot of the current range with the memory channels marked, filled by the DX scan.
static void LiveRange() {
  range = Limits(zoom);
  memset(level, 0, sizeof level);
  memset(peak, 0, sizeof peak);
  memset(marks, 0, sizeof marks);
  if (scanstart <= scanstop) {
    for (int i = scanstart; i <= scanstop; i++) {
      int f = presets[i].frequency;
      if (presets[i].band == band && f >= range.lo && f <= range.hi) marks[range.column(f)] = 1;
    }
  }
  Plot();
}

// Filter of the sweep. On FM the tuner chooses for steps of 50 kHz and more: that shows the real level of a
// station and loses the fewest. Zoomed in further 36 kHz gives the sharper picture. AM uses 3 kHz. Only the
// tuner is set; the chosen bandwidth stays as it is and comes back when the sweep ends.
static void SweepBandwidth() {
  if (!OnFM()) radio.setAMBandw(3);
  else if (range.step >= 5) radio.setFMABandw();
  else radio.setFMBandw(36);
}

static void TunedBandwidth() {
  if (OnFM()) {
    if (BWset == 0 || BWset > FM_FILTERS) radio.setFMABandw(); else radio.setFMBandw(FMWidths[BWset]);
  } else if (SSBActive()) {
    radio.setSSBBandw(BWset);
  } else {
    radio.setAMFilter(BWset);
  }
}

// Start a sweep. With reset the range follows the zoom and the peak hold starts over.
static void Begin(bool reset) {
  if (!OnFM()) ptyPage = false;
  if (!scandxmode) dxView = false;
  if (reset) {
    range = Limits(zoom);
    memset(peak, 0, sizeof peak);
  }
  memset(level, 0, sizeof level);
  running = true;
  waiting = false;
  point = 0;
  painted = -1;
  radio.setMute();
  SweepBandwidth();
  Axes();
  tft.fillRect(46, 46, 200, 50, BackgroundColor);
  Print(textUI(358), 153, 47, PrimaryColor);
}

// Back to the tuned frequency after a sweep.
static void Restore() {
  if (!running) return;
  running = false;
  waiting = false;
  TunedBandwidth();
  TuneRaw(Current());
  delay(OnFM() ? 6 : 9);
  radio.clearRDS(fullsearchrds);
  aftimer = millis();
  if (SQ || XDRMute) radio.setMute(); else radio.setUnMute();
  ShowFreq(0);
  if (!OnFM()) TuneRaw(Current());
  BWreset = true;
}

// One sweep point per call: tune, come back after the settling time, read and draw.
static void Tick() {
  if (!running) return;
  int f = range.freq(point);
  if (!waiting) {
    TuneRaw(f, true);
    started = millis();
    waiting = true;
    return;
  }
  if (millis() - started < (OnFM() ? SETTLE_FM : SETTLE_AM)) return;
  waiting = false;
  int16_t db = 0, offset;
  uint16_t a, b, bw, m;
  int8_t cn;
  int sum = 0, reads = 0;
  for (int i = 0; i < (OnFM() ? READS_FM : 1); i++) {
    if (OnFM() ? radio.getStatus(db, a, b, offset, bw, m, cn) : radio.getStatusAM(db, a, b, offset, bw, m, cn)) {
      sum += db;
      reads++;
    }
  }
  int x = range.column(f);
  int h = reads ? Height(sum / reads) : 0;
  for (int j = painted + 1; j < x; j++) {                                                       // Columns between two sweep points are interpolated
    int y = painted < 0 ? h : level[painted] + (h - level[painted]) * (j - painted) / (x - painted);
    level[j] = y;
    if (y > peak[j]) peak[j] = y;
    Column(j);
  }
  if (h > level[x]) level[x] = h;
  if (level[x] > peak[x]) peak[x] = level[x];
  Column(x);
  painted = x;
  if (x < PLOT_COLUMNS - 1) tft.drawFastVLine(PLOT_LEFT + 1 + x, PLOT_TOP, PLOT_ROWS, SignificantColor);
  point++;
  if (point % 8 == 1 || point == range.points()) {
    tft.fillRect(46, 68, 200, 22, BackgroundColor);
    Print(Label(f) + "   " + String(point * 100 / range.points()) + "%", 153, 70, ActiveColor);
  }
  if (point == range.points()) {
    Scale();
    if (continuous) {
      Begin(false);
    } else {
      Restore();
      Plot();
      if (scandxmode) scantimer = millis();
    }
  }
}

static void Tune(int f) {
  if (Current() == f) return;
  if (tunemode == TUNE_MEM) {
    tunemode = TUNE_MAN;
    ShowTuneMode();
  }
  ApplyBandMatch(band, f);
  if (band == BAND_SW) DivdeSWMIBand();
  store = true;
  if (XDRGTKUSB || XDRGTKTCP) AnnounceFreq();
}

// Leave the view: the main screen is rebuilt with the tuning and the bandwidth kept.
static void Home() {
  const byte previousBW = BWset;
  BuildDisplay();
  leave = true;
  SelectBand();
  if (BWset != previousBW) {
    BWset = previousBW;
    doBW();
  }
  if (band > BAND_GAP && band != BAND_AIR) radio.SetFreqAM(Current());
}

// The MPX spectrum. The tuner copies 512 samples of the signal to its memory, which are read over I2C.
#define MPX_BINS       256  // Physical bins up to Nyquist, both sample rates
#define MPX_BLOCK      4                                                                        // Columns sent to the display at once
#define MPX_TIME       50                                                                       // ms for spectra in one pass of the main loop

struct MpxWork {
  MpxMeter meter;
  uint32_t tunedAt;
  int8_t samples[MPX_SAMPLES];
  float re[MPX_SAMPLES], im[MPX_SAMPLES], power[MPX_BINS], trace[MPX_SAMPLES];
  bool first;
};
static MpxWork *work;

using LiveRF::Fft;

// What the spectrum reads of a tone of a known deviation, divided by that deviation, per frequency (kHz): measured with a generator on
// V205 with tones of 10 kHz deviation. The tuner and the window lose a little more of the signal higher up; every reading is divided by it
static float MpxResponse(float hz) {
  static const float khz[] = {1, 2, 5, 8, 12, 15, 19, 25, 30, 38, 45, 50, 57, 62, 68, 73};
  static const float ratio[] = {1.0034f, 1.0043f, 1.0045f, 1.0030f, 1.0012f, 0.9986f, 0.9955f, 0.9955f, 0.9949f, 0.9684f, 0.9602f, 0.9650f, 0.9646f, 0.9386f, 0.9279f, 0.9268f};
  const byte points = sizeof(khz) / sizeof(khz[0]);
  const float k = hz / 1000;
  if (k <= khz[0]) return ratio[0];
  for (byte i = 1; i < points; i++) {
    if (k <= khz[i]) return ratio[i - 1] + (ratio[i] - ratio[i - 1]) * (k - khz[i - 1]) / (khz[i] - khz[i - 1]);
  }
  return ratio[points - 1];
}

static void MpxDraw(unsigned long rate) {
  if (Tuner_Polar_Locked() != polarView) {                                                      // The lines move: the whole plot and the scale again
    polarView = !polarView;
    mpxFull = true;
    InfoRow(true);
  }
  bool redraw = mpxFull;
  mpxFull = false;
  static uint8_t votes;                                                                          // Spectra in a row that want another scale
  const int n = Tuner_MPX_Samples(), bins = MPX_BINS * n / MPX_SAMPLES;
  const float full = 14540.0f / 256 * n / 4 * 168750.0f / rate;                                 // 75 kHz deviation in a bin, measured with a generator at the rate of 168750 (see Tuner_Deviation())
  const int h=n; // 2n real FFT via n complex values, 2x zero padding
  float mean = 0;
  int32_t energy=0;
  for (int i=0;i<n;++i) {
    const int v=work->samples[i];
    mean+=v; energy+=v*v;
  }
  mean /= n;
  for (int i = 0; i < n/2; i++) {                                                                 // Even samples as real part, odd as imaginary: half the work
    work->re[i] = (work->samples[2 * i] - mean) * (0.5f - 0.5f * cosf(2 * PI * 2 * i / n));
    work->im[i] = (work->samples[2 * i + 1] - mean) * (0.5f - 0.5f * cosf(2 * PI * (2 * i + 1) / n));
  }
  for(int i=n/2;i<h;i++)work->re[i]=work->im[i]=0;
  Fft(work->re, work->im, h);
  float correction = 0;
  for (int k = 0; k < h; k++) {
    const int m = (h - k) % h;
    const float evenRe = (work->re[k] + work->re[m]) / 2, evenIm = (work->im[k] - work->im[m]) / 2;
    const float oddRe = (work->im[k] + work->im[m]) / 2, oddIm = (work->re[m] - work->re[k]) / 2;
    const float c = cosf(2 * PI * k / (2*n)), s = -sinf(2 * PI * k / (2*n));
    const float re = evenRe + c * oddRe - s * oddIm, im = evenIm + c * oddIm + s * oddRe;
    const float loss = cosf(PI / 2 * k / (2*n));                                                    // Of the average of two samples
    const float response = MpxResponse(k * float(rate) / (2*n));
    const float p = (re * re + im * im) / (full * full * loss * loss * response * response);
    // Even bins are the original transform. Keep display smoothing out of measurements.
    work->trace[k]=work->first?p:work->trace[k]+0.18f*(p-work->trace[k]);
    if((k&1)==0 && k/2<bins){
      const int j=k/2;
      if(j)correction+=p*(1.0f-loss*loss*response*response);
      work->power[j]=work->first?p:work->power[j]+0.3f*(p-work->power[j]);
    }
  }
  work->first = false;
  // Raw sample energy retains bass across the ~3 ms captures. Remove DC
  // once per second. FFT correction uses Hann power bandwidth 1.5.
  const uint32_t stamp=millis();
  if(stamp-work->tunedAt>=300){
    const float scale=75.f*n/(4.f*full);
    mpxPower=work->meter.add(stamp,mean*scale,energy*scale*scale/n+correction*1875.f);
    dbrReady=work->meter.used==60;
    dbrLast=stamp;
  }
  // The bottom of the plot follows the noise floor: the level that 10 % of the spectrum stays under, with 3 dB room
  if(!fixedMpx){
    float *sorted = work->re;                                                                     // Free after the spectrum is made, and large enough
    const int last = min(bins, int(73000 * n / rate));
    for (int k = 1; k < last; k++) sorted[k - 1] = work->power[k];
    std::nth_element(sorted, sorted + last / 10, sorted + last - 1);
    const float floor = 10 * log10f(sorted[last / 10] + 1e-9f) - 3;
    int range = constrain(int(-floor + 3) / 4 * 4, 20, 80);
    if (range != mpxRange && (range > mpxRange || -floor < mpxRange - 7)) {                    // Down only with 3 dB to spare
      if (++votes >= 8) {                                                                       // And for half a second: not for the mute of a tuning step
        votes = 0;
        mpxRange = range;
        for (int k = 0; k < PLOT_COLUMNS; k++) peak[k] = 0;
        for (int i = 0; i < 5; i += 2) {
          tft.fillRect(1, 101 + 11 * i, PLOT_LEFT - 2, 16, BackgroundColor);
          ScaleLabel(i);
        }
        redraw = true;
      }
    } else {
      votes = 0;
    }
  }
  // A sine of 75 kHz gives 1.5 in total over the bins of its window
  const float bin = float(rate) / n;
  auto deviation = [&](float from, float to) {
    float sum = 0;
    for (int k = ceilf(from / bin); k <= int(to / bin) && k < bins; k++) sum += work->power[k];
    return 75 * sqrtf(sum / 1.5f);
  };
  const float pilot = polarView ? 31250 : 19000;
  pilotKHz = deviation(pilot - 2.5f * bin, pilot + 2.5f * bin);
  rdsKHz = deviation(54600, 59400);
  uint16_t pixels[PLOT_ROWS * MPX_BLOCK];
  int leftBefore = -1, leftNow = -1;                                                            // The top row of the column on the left, before and now
  for (int x = 0; x < PLOT_COLUMNS; x += MPX_BLOCK) {
    int bottom = PLOT_ROWS, top = 0;                                                            // Only the rows that change go to the display
    auto changes = [&](int before, int now) {
      if (before == now) return;
      bottom = min(bottom, min(before, now) - 1);
      top = max(top, max(before, now));
    };
    for (int k = x; k < x + MPX_BLOCK; k++) {
      const float stepHz=float(upperHz[mpxPage]-lowerHz[mpxPage])/(PLOT_COLUMNS-1);
      const float pos=(lowerHz[mpxPage]+k*stepHz)*2/bin;
      float p=0;
      if(pos<=h-1){
        const int j=min(int(pos),h-2);
        // Log interpolation avoids a broad shoulder on steep slopes.
        const float u=work->trace[j]+1e-12f, v=work->trace[j+1]+1e-12f;
        p=u*powf(v/u,pos-j);
        if(stepHz>bin/2){
          const float half=stepHz/bin;
          for(int q=max(0,int(ceilf(pos-half)));q<=pos+half && q<h;q++)p=max(p,work->trace[q]);
        }
      }
      const int oldLevel = Eighths(level[k]), oldPeak = Row(peak[k]);
      level[k] = constrain(int(201 + 10 * log10f(p + 1e-9f) * 200 / mpxRange), 1, 201);
      if (level[k] > peak[k]) peak[k] = level[k];
      const int now = Eighths(level[k]);
      if (now != oldLevel) {                                                                    // The rows with a part of the top in them
        bottom = min(bottom, min(oldLevel, now) / 8);
        top = max(top, (max(oldLevel, now) + 7) / 8);
      }
      int lowBefore, highBefore, lowNow, highNow;                                               // The outline, also when only the left column moved
      Outline(TopRow(oldLevel), leftBefore, lowBefore, highBefore);
      Outline(TopRow(now), leftNow, lowNow, highNow);
      if (lowBefore != lowNow || highBefore != highNow) {
        if (highBefore >= lowBefore) { bottom = min(bottom, lowBefore); top = max(top, highBefore + 1); }
        if (highNow >= lowNow) { bottom = min(bottom, lowNow); top = max(top, highNow + 1); }
      }
      leftBefore = TopRow(oldLevel);
      leftNow = TopRow(now);
      if (hold) changes(oldPeak, Row(peak[k]));
    }
    bottom = max(bottom, 0);
    if (redraw) {                                                                               // All rows, over the old picture: no black first
      bottom = 0;
      top = PLOT_ROWS;
    }
    if (bottom >= top) continue;
    for (int i = 0; i < MPX_BLOCK; i++) Pixels(x + i, -10, pixels + i, MPX_BLOCK, bottom, top);
    tft.pushImage(PLOT_LEFT + x, PLOT_TOP + PLOT_ROWS - top, MPX_BLOCK, top - bottom, pixels + (PLOT_ROWS - top) * MPX_BLOCK);
  }
}

// Another station: the average and the peaks start again
static void MpxRestart() {
  work->first = true;
  work->tunedAt=millis();
  work->meter.reset(work->tunedAt+300);
  dbrReady=false;
  mpxPower = NAN;
  memset(peak, 0, sizeof peak);
  if (hold) mpxFull = true;                                                                     // The old line goes
  drawnFreq = Current();
  drawnBand = band;
}

static int Buttons();

// As many spectra as fit in the time, at least one. The rest of the loop takes about 20 ms
static void MpxStep() {
  unsigned long rate, start = millis(), took = 0;
  if (drawnFreq != Current() || drawnBand != band) MpxRestart();
  do {
    const unsigned long now = millis();
    if (radio.readMPX(work->samples, rate)) MpxDraw(rate);
    took = millis() - now;
  } while (millis() - start + took <= MPX_TIME && !rotary && !Buttons());
}

// Every way to leave the plot ends here
static void Hide() {
  spectrumvisible = false;
  if (liveOpen) LiveEnd(false);
  if (!mpx) return;
  if(radio.scaLive()){radio.sca67(false);TunedBandwidth();}
  scaPanel=false;
  scaNotice=0;
  mpx = false;
  radio.setMPX(false);
  free(work);
  work = nullptr;
}

static void Close() {
  if (liveOpen) {
    spectrumvisible = false;
    waterfall = false;
    RestoreScopeMeters();
    ClearLive((!view || stalled) ? LiveMessage() : String(""));
    if (view && !stalled && view->plot.valid() && view->block.dialHz == DialHz()) PaintLive();
    return;
  }
  Hide();
  Restore();
  cueBack();
  Home();
  if (scandxmode) {                                                                             // The scan goes on without the plot
    hidden = true;
    ShowMemoryPos();
    BWreset = true;
    scantimer = millis();
  }
}

// Input. The buttons are read through ReadButton() so the Attaky keys work too; a press is
// reported on release, as a short or a long one. The touch events come in through SpectrumTouch().

static int held;
static unsigned long heldSince;
static bool ignoreKeys;                                                                         // The opening chord is still held
static bool touchPlot, touchFreq;                                                               // A finger landed on the plot or on the frequency, decided on release
static unsigned long touchAt;
static uint16_t touchX;

static int Buttons() {
  return ReadButton(MODEBUTTON) == LOW ? 1 : ReadButton(BANDBUTTON) == LOW ? 2 : ReadButton(BWBUTTON) == LOW ? 3 : ReadButton(ROTARY_BUTTON) == LOW ? 4 : 0;
}

static bool TouchRead(uint16_t &x, uint16_t &y) {
#ifdef ATTAKY
  return AttakyTouchRead(x, y);
#else
  return hardwaremodel == PORTABLE_TOUCH_ILI9341 && tft.getTouchRawZ() > 100 && tft.getTouch(&x, &y) && x < 320 && y < 240;
#endif
}

static bool TouchDown() {
  uint16_t x, y;
  return TouchRead(x, y);
}

// While a sweep runs the main loop does not reach its touch reader, so the panel is read here.
static void TouchWhileSweeping() {
  static bool finger;
  uint16_t x, y;
  if (!TouchRead(x, y)) {
    finger = false;
    return;
  }
  if (finger) return;
  finger = true;
  SpectrumTouch(x, y);
}

static void WaitForRelease() {
  while (Buttons()) delay(5);
  rotary = 0;
  touchrepeat = false;
  screensavertimer = tottimer = millis();
}

static SpectrumKey Poll() {
  int b = Buttons();
  if (ignoreKeys) {
    if (b) return KEY_NONE;
    ignoreKeys = false;
  }
  if (b == 1) {                                                                                 // MODE acts at once, like leaving every other screen
    held = 0;
    WaitForRelease();
    return KEY_BACK;
  }
  if (held) {
    if (b) return KEY_NONE;
    int k = held;
    held = 0;
    const unsigned long duration = millis() - heldSince;
    bool longpress = duration >= LONG_PRESS;
    if (k == 2) return longpress ? KEY_HOLDBAND : KEY_BAND;
    if (k == 3) return longpress ? KEY_HOLDWIDTH : KEY_WIDTH;
    if (liveOpen && !longpress && duration >= 500) return KEY_GRID;
    return longpress ? KEY_HOLDCLICK : KEY_CLICK;
  }
  if (b) {
    held = b;
    heldSince = millis();
    return KEY_NONE;
  }
  if (rotary) {
    if (liveOpen && LiveEncoderTune(true)) return KEY_NONE;
    int d = rotary;
    rotary = 0;
    return d < 0 ? KEY_NEXT : KEY_PREV;                                                         // -1 is a step up on the main screen, the encoder direction setting is already applied
  }
  return KEY_NONE;
}

static void TuneStep(int dir, int tapped) {
  int f = Current();
  int step = DialStep(), origin = band == BAND_OIRT ? int(LowEdgeOIRTSet) : band == BAND_FM && step == 20 ? 10 : 0;
  if (tapped >= 0) f = range.lo + (constrain(tapped - PLOT_LEFT, 0, PLOT_COLUMNS - 1) * (range.hi - range.lo) + (PLOT_COLUMNS - 1) / 2) / (PLOT_COLUMNS - 1);
  else f += step * dir;
  Tune(range.snap(f, step, origin));
  ShowFreq(0);
  if (!OnFM()) TuneRaw(Current());
  InfoRow(true);
  Cursor();
}

static bool ChooseSW();

// Returns false when the view closes.
static bool switchSca(bool on){
  if(!radio.scaLive())radio.setMPX(false);
  bool ok=radio.sca67(on);
  scaPanel=radio.scaLive();
  if(!scaPanel){
    TunedBandwidth();
    if(!radio.setMPX(true))return false;
  }
  scaCheckAt=millis();
  scaNotice=ok?0:millis()+20000;
  mpxValues=true;
  previousInfo="";
  mpxFull=true;
  MpxRestart();
  if(scaPanel){
    tft.fillRect(1,101,318,79,BackgroundColor);
    tftPrint(ACENTER,"SCA 67 kHz",160,104,ActiveColor,ActiveColorSmooth,28);
    tftPrint(ACENTER,"HOLD BAND FOR FM",160,139,PrimaryColor,PrimaryColorSmooth,16);
  } else Axes();
  InfoRow(true);
  return true;
}

static bool Input() {
  SpectrumKey k = Poll();
  if (k == KEY_BACK) return false;
  if (liveOpen) {
    if (k == KEY_BAND || k == KEY_HOLDBAND) {
      Close();
      LiveEnd(false);
      doBandToggle();
    } else LiveKeys(k);
    return true;
  }
  if (k != KEY_NONE) touchPlot = touchFreq = false;

  int tapped = -1;
  if (touchPlot && !TouchDown()) {
    touchPlot = false;
    tapped = touchX;
  }
  if (touchFreq && (!TouchDown() || millis() - touchAt >= LONG_TOUCH)) {
    touchFreq = false;
    continuous = false;
    k = millis() - touchAt >= LONG_TOUCH ? KEY_WIDTH : KEY_BAND;
  }

  if (mpx) {
    if(k==KEY_HOLDBAND)return switchSca(!radio.scaLive());
    if(radio.scaLive()){
      if(k==KEY_WIDTH || k==KEY_BAND){
        radio.scaVolume(k==KEY_WIDTH?3:-3);
        InfoRow(true);
        return true;
      }
      if(k==KEY_NEXT || k==KEY_PREV)return switchSca(false);
      return true;
    }
    if(k==KEY_BAND || k==KEY_HOLDWIDTH){
      if(k==KEY_BAND){
        mpxPage=(mpxPage+1)%3;
        mpxValues=false;
      } else {
        fixedMpx=!fixedMpx;
        mpxRange=fixedMpx?72:60;
      }
      memset(peak,0,sizeof peak);
      memset(level,0,sizeof level);
      mpxFull=true;
      previousInfo="";
      Axes();
    } else if (k == KEY_WIDTH || k == KEY_CLICK) {
      mpxValues = !mpxValues;
      previousInfo = "";
      InfoRow(true);
    } else if (k == KEY_HOLDCLICK) {
      hold = !hold;
      memcpy(peak, level, sizeof peak);
      mpxFull = true;
      previousInfo = "";
      InfoRow(true);                                                                              // The mark of the hold is in the strip
    } else if (k == KEY_NEXT || k == KEY_PREV) {
      const int step = DialStep(), origin = band == BAND_OIRT ? int(LowEdgeOIRTSet) : step == 20 ? 10 : 0;
      Tune(Limits(0).snap(Current() + (k == KEY_NEXT ? step : -step), step, origin));
      ShowFreq(0);
      InfoRow(true);
    }
    return true;
  }

  if (scandxmode) {                                                                             // The scan drives the plot
    if (k == KEY_HOLDWIDTH) {                                                                   // Stop the scan, keep the plot
      Restore();
      cancelDXScan();
      Plot();
      return true;
    }
    if (k == KEY_HOLDBAND) {                                                                    // Auto scale follows the readings so far
      autoscale = !autoscale;
      Scale();
      if (!running) Plot();
      return true;
    }
    if (k == KEY_WIDTH || k == KEY_BAND) return true;
    if (k == KEY_CLICK) {                                                                       // Zoom: an empty window around the scan position
      Restore();
      zoom = (zoom + 1) % 4;
      LiveRange();
      scantimer = millis();
      return true;
    }
    if (k == KEY_NEXT || k == KEY_PREV || tapped >= 0) {                                        // Tuning stops the scan
      Restore();
      cancelDXScan();
    }
  }

  if (k == KEY_HOLDWIDTH) {
    continuous = !continuous;
    if (!continuous) {
      Restore();
      Plot();
    } else {
      Begin(false);
    }
  } else if (k == KEY_WIDTH) {
    Begin(false);
  } else if (k == KEY_HOLDCLICK) {
    hold = !hold;
    memcpy(peak, level, sizeof peak);
    if (!running) Plot();
  } else if (k == KEY_CLICK) {
    zoom = (zoom + 1) % 4;
    Begin(true);
  } else if (k == KEY_HOLDBAND) {                                                               // Auto scale; during a sweep it applies when the sweep ends
    autoscale = !autoscale;
    if (!running) {
      Scale();
      Plot();
    }
  } else if (k == KEY_BAND) {
    Restore();
    if (band == BAND_SW) {                                                                      // The metre band grid instead of the next band
      if (!ChooseSW()) {
        Home();
        Plot();
        return true;
      }
    } else {
      if (tunemode == TUNE_MEM) tunemode = TUNE_MAN;
      doBandToggle();
      if (band == BAND_AIR) return false;
    }
    Home();
    zoom = 0;
    Begin(true);
  } else if (!running && (k == KEY_NEXT || k == KEY_PREV || tapped >= 0)) {
    TuneStep(k == KEY_NEXT ? 1 : -1, tapped);
  }
  return true;
}

void SpectrumTouch(uint16_t x, uint16_t y) {
  screensavertimer = tottimer = millis();
  touchrepeat = false;
  if (y < 32) {                                                                                 // Top strip: leave, like MODE
    Close();
    return;
  }
  if (liveOpen || running) return;
  if (y >= 161) {
    if (y < 180 && OnFM()) {                                                                    // Measurement strip: quality values or PTY
      if (mpx) mpxValues = !mpxValues; else ptyPage = !ptyPage;
      InfoRow(true);
    }
    return;
  }
  if (y >= 101) {                                                                               // The plot: tune there
    if (mpx) return;
    touchPlot = true;
    touchAt = millis();
    touchX = x;
    return;
  }
  if (y >= 32) {
    if (x > 60 && x < 240 && y > 40) {                                                          // The frequency: next band, or hold to sweep again
      if (mpx) return;
      touchFreq = true;
      touchAt = millis();
      return;
    }
    if (x < 43 && y > 33) {
      doTuneMode();
    } else if (x >= 248 && y >= 36 && y < 55) {                                                 // Bandwidth badge: the selector takes over the screen
      Hide();
      Restore();
      Home();
      WaitForRelease();
      BWSelectorOpen();
    } else if (x >= 248 && y >= 55 && y < 80) {
      toggleiMSEQ();
    }
  }
}

static void Tile(int x, int y, int w, int h, const String &s, bool on, bool other) {
  int bg = on ? ActiveColor : FrameColor;
  tft.fillRoundRect(x + 1, y + 1, w - 2, h - 2, 4, bg);
  tft.drawRoundRect(x + 1, y + 1, w - 2, h - 2, 4, ActiveColor);
  tftPrint(ACENTER, s, x + w / 2, y + (h - 16) / 2, on ? BackgroundColor : other ? SecondaryColor : ActiveColor, bg, 16);
}

// Short wave metre band grid: a tile per band (the amateur bands in another colour), the encoder
// or BAND moves, its push or a tap picks the band and tunes to the last frequency used there, or
// to its lower edge. MODE leaves the grid. Returns true when a band was chosen.
static bool ChooseSW() {
  int index = SWIndex(Current()), old = -1;
  if (index < 0) index = 7;                                                                     // 49 m
  bool finger = TouchDown();
  tft.fillScreen(BackgroundColor);
  tftPrint(ALEFT, "SW", 8, 10, ActiveColor, ActiveColorSmooth, 16);
  for (;;) {
    if (old != index) {
      for (int i = 0; i < SW_BANDS; i++) if (old < 0 || i == old || i == index) Tile((i % 5) * 64, 36 + (i / 5) * 30, 64, 30, String(swbands[i].meters) + " m", i == index, swbands[i].amateur);
      old = index;
      tft.fillRect(40, 4, 280, 28, BackgroundColor);
      tftPrint(ARIGHT, String(swbands[index].lo) + " - " + String(swbands[index].hi) + " kHz", 312, 10, PrimaryColor, PrimaryColorSmooth, 16);
    }
    SpectrumKey k = Poll();
    if (k == KEY_BACK) return false;
    if (k == KEY_NEXT || k == KEY_BAND || k == KEY_HOLDBAND) index = (index + 1) % SW_BANDS;
    if (k == KEY_PREV) index = (index + SW_BANDS - 1) % SW_BANDS;
    if (k == KEY_CLICK) break;
    uint16_t x, y;
    if (TouchRead(x, y)) {
      if (finger) continue;
      finger = true;
      if (y < 36) return false;
      if (y >= 186) continue;
      if ((y - 36) / 30 * 5 + x / 64 >= SW_BANDS) continue;
      index = (y - 36) / 30 * 5 + x / 64;
      break;
    }
    finger = false;
  }
  const ShortBand &s = swbands[index];
  int f = s.last;
  Tune(f >= s.lo && f <= s.hi ? f : s.lo);
  return true;
}

// The grid from the main screen. Returns false when it does not apply, so the key goes on.
bool SpectrumSWGrid() {
  if (band != BAND_SW || spectrumvisible || screenmute || keylock || menu || memorystore || scandxmode || XDRScan || freq_in) return false;
  if (advancedRDS || afscreen || rdsstatscreen) return false;
  WaitForRelease();
  cueOpen();
  if (!ChooseSW()) cueBack();
  Home();
  WaitForRelease();
  return true;
}

// Common start: the keys still held from the opening chord are ignored until released, so the
// sweep starts on the press itself.
static void Show() {
  ignoreKeys = true;
  rotary = 0;
  touchrepeat = false;
  screensavertimer = tottimer = millis();
  held = 0;
  ptyPage = touchPlot = touchFreq = false;
  continuous = false;
  hold = false;
  zoom = 0;
  previousInfo = "";
  spectrumvisible = true;
}

bool SpectrumOpen() {
  if (screenmute || freq_in || advancedRDS || afscreen || rdsstatscreen || menu || keylock || scandxmode || memorystore || XDRScan || spectrumvisible) return false;
  if (!OnFM()) {
    if (!Eligible()) return false;
    if (!liveOpen) LiveStart();
    Show();
    CWDecode();
    LiveKeys(KEY_BAND); // expand the automatic compact spectrum
    return true;
  }
  cueOpen();
  Show();
  Begin(true);
  return true;
}

void SpectrumClose() {
  if (spectrumvisible) Close();
}

bool SpectrumMPXOpen() {
  if (!OnFM() || spectrumvisible || screenmute || freq_in || advancedRDS || afscreen || rdsstatscreen || menu || keylock || scandxmode || memorystore || XDRScan) return false;
  work = (MpxWork*)malloc(sizeof(MpxWork));
  if (!work) return false;
  if (!radio.setMPX(true)) {                                                                    // Not with this tuner
    free(work);
    work = nullptr;
    return false;
  }
  cueOpen();
  Show();
  loadTrim();
  mpxPage=0;
  mpxRange=fixedMpx?72:60;
  mpxFull=true;
  mpx = true;
  mpxValues = true;
  dxView = false;
  memset(level, 0, sizeof level);
  MpxRestart();
  oldCursor = -10;
  Plot();
  return true;
}

static bool DXShow() {
  if (!scandxmode || !OnFM() || screenmute || keylock || spectrumvisible) return false;
  if (hidden && dxView && drawnBand == band && Current() >= range.lo && Current() <= range.hi) { // Back as it was, zoom included
    int keep = zoom;
    Show();
    zoom = keep;
    hidden = false;
    Plot();
    return false;
  }
  Show();
  hidden = false;
  dxView = true;
  LiveRange();
  return true;
}

void SpectrumDXStart() {
  hidden = false;
  if (DXShow()) Begin(true);                                                                    // One snapshot of the band, the scan fills in the rest
}

void SpectrumDXShow() {
  DXShow();
}

// A reading of the DX scan on the frequency it sits on: level, and a mark when it found a
// signal or confirmed a PI.
void SpectrumDXSample() {
  if (!spectrumvisible || !dxView || running || !OnFM()) return;
  int f = Current();
  if (drawnBand != band || f < range.lo || f > range.hi) LiveRange();
  if (f >= range.lo && f <= range.hi) {
    int x = range.column(f);
    level[x] = Height(SStatus);
    if (level[x] > peak[x]) peak[x] = level[x];
    if (RDSstatus && radio.rds.piLocked) marks[x] = 3;
    else if (USN < fmscansens * 30 && WAM < 230 && OStatus < 80 && OStatus > -80 && marks[x] != 3) marks[x] = 2;
    if (autoscale && (level[x] < scaleLo || level[x] > scaleHi)) {                              // A reading outside the scale widens it
      Scale();
      Plot();
    } else {
      Column(x, x);
      Cursor();
    }
  }
}

bool SpectrumLoop() {
  if (!spectrumvisible) return false;
  if (screenmute) {                                                                             // Screen switched off during a sweep
    Hide();
    Restore();
    return false;
  }
  if (Buttons() || rotary) screensavertimer = tottimer = millis();
  if (!Input()) {
    Close();
    return true;
  }
  if (!spectrumvisible) return true;                                                            // Closed from the touch handler
  if (running) {
    TouchWhileSweeping();
    if (running) Tick();
    return true;
  }
  return false;
}

bool SpectrumLoopEnd() {
  if (liveOpen && (!Eligible() || band != liveBand || liveMode != Demod())) {
    spectrumvisible = false;
    LiveEnd(false);
  }
  if (!spectrumvisible && !liveOpen && Eligible()) LiveStart();
  if (liveOpen) {
    LiveStep();
    if (view && waterfall && spectrumvisible)
      view->canvas.drawMeter(tft,LiveMeterFont(),LiveLook,unit,DialHz(),millis());
    return spectrumvisible;
  }
  if (!spectrumvisible) return false;
  if (batteryWarningActive || screenmute || menu || band == BAND_AIR) {                         // Something else took the screen
    Hide();
    Restore();
    return false;
  }
  if (mpx) {
    if (!OnFM() || scandxmode) {
      Close();
      return true;
    }
    if(scaPanel && !radio.scaLive()){Close();return true;}
    if(radio.scaLive() && millis()-scaCheckAt>750){
      scaCheckAt=millis();
      if(!Tuner_SCA_Check(false)){
        if(!switchSca(false)){Close();return true;}
        scaNotice=millis()+5000;
      }
    }
    if(!scaPanel)MpxStep();
    else delay(5);
    InfoRow(false);
    return true;
  }
  if (drawnBand != band || drawnFreq != Current()) {                                            // Tuned from elsewhere, for instance by XDR-GTK or the DX scan
    if (drawnBand != band || Current() < range.lo || Current() > range.hi) {
      if (scandxmode) {
        LiveRange();
        return true;
      }
      zoom = 0;
      Begin(true);
      return true;
    }
    Cursor();
  }
  InfoRow(false);
  return true;
}
