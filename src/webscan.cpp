#include "comms.h"
#include "constants.h"
#include "icons.h"
#include "webscan.h"
#include <WebServer.h>

// Non-blocking spectral sweep for the built-in web remote.
// Same acquisition as XDR-GTK's Sa/Sb/Sc + bare S scan: 84 kHz FM / 3 kHz AM filter,
// 5 ms / 8 ms settle, one level reading per point, Data_Accelerator on. The web page
// draws it on the same fixed 3 - 84 dB scale. One point per loop pass keeps HTTP,
// RDS and the keypad responsive.

#define WEBSCAN_MAX_POINTS 700
#define WEBSCAN_FM_BW 4                                                                          // FMWidths[4] = 84 kHz, XDR-GTK's scan_bw = 12

static bool wsActive = false;
static bool wsAm = false;
static unsigned int wsStart = 87500;
static unsigned int wsEnd = 108000;
static unsigned int wsStep = 100;
static unsigned int wsTotal = 0;
static unsigned int wsDone = 0;
static bool wsWaiting = false;
static unsigned long wsTunedMs = 0;
static bool wsSavedAccel = false;

static uint32_t wsFreq[WEBSCAN_MAX_POINTS];   // kHz (FM up to 108500 needs >16 bits)
static int16_t wsLevel[WEBSCAN_MAX_POINTS];   // dBuV * 10

static byte wsSavedBand;
static byte wsSavedBW;
static unsigned int wsSavedFreq;
static unsigned int wsSavedFreqOIRT;
static unsigned int wsSavedFreqAM;
static unsigned int wsSavedFreqAIR;

bool WebScanActive() {
  return wsActive;
}

void WebScanStop() {
  if (!wsActive) return;
  wsActive = false;
  wsWaiting = false;
  Data_Accelerator = wsSavedAccel;
  XDRScan = false;

  if (!XDRMute) {
    radio.setUnMute();
    radio.setVolume(VolSet);
  }

  band = wsSavedBand;
  frequency = wsSavedFreq;
  frequency_OIRT = wsSavedFreqOIRT;
  frequency_AM = wsSavedFreqAM;
  frequency_AIR = wsSavedFreqAIR;
  switch (band) {
    case BAND_LW: frequency_LW = frequency_AM; break;
    case BAND_MW: frequency_MW = frequency_AM; break;
    case BAND_SW: frequency_SW = frequency_AM; break;
  }
  BuildDisplay();
  SelectBand();
  BWset = wsSavedBW;
  doBW();
  if (band < BAND_GAP && (BWset == 0 || BWset > FM_FILTERS)) radio.setFMABandw();               // doBW() leaves auto bandwidth alone
}

// XDR-GTK sends Sw84000 for FM (scan_bw = 12) and Sw0 for AM, which the firmware
// turns into an 84 kHz / 3 kHz sweep filter. Only the tuner is set; BWset stays untouched.
static void SweepBandwidth() {
  if (wsAm) radio.setAMBandw(3);
  else radio.setFMBandw(FMWidths[WEBSCAN_FM_BW]);
}

static bool WebScanStart(unsigned int start, unsigned int end, unsigned int step, bool am) {
  if (wsActive) WebScanStop();
  if (menu || scandxmode || XDRGTKUSB || XDRGTKTCP) return false;

  if (am) {
    if (start < 144 || end > 30000 || start >= end || step < 1) return false;
  } else {
    if (start < 64000 || end > 108500 || start >= end || step < 10) return false;
  }
  unsigned int total = (end - start) / step + 1;
  if (total > WEBSCAN_MAX_POINTS) return false;

  wsSavedBand = band;
  wsSavedBW = BWset;
  wsSavedFreq = frequency;
  wsSavedFreqOIRT = frequency_OIRT;
  wsSavedFreqAM = frequency_AM;
  wsSavedFreqAIR = frequency_AIR;
  wsSavedAccel = Data_Accelerator;

  radio.setMute();
  if (!screenmute) drawIcon(249, 4, Speaker, 28, 24, PrimaryColor);

  XDRScan = true;
  Data_Accelerator = true;
  wsAm = am;
  wsStart = start;
  wsEnd = end;
  wsStep = step;
  wsTotal = total;
  wsDone = 0;
  wsWaiting = false;
  wsTunedMs = millis();
  wsActive = true;

  if (!am && band > BAND_GAP) {
    band = BAND_FM;
    SelectBand();
    delay(50);                                                                                   // Same settling as XDR-GTK after a band change
  }
  SweepBandwidth();
  return true;
}

void WebScanLoop() {
  if (!wsActive) return;
  if (menu || scandxmode || XDRGTKUSB || XDRGTKTCP) {
    WebScanStop();
    return;
  }
  unsigned int f = wsStart + wsDone * wsStep;
  if (!wsWaiting) {
    if (wsAm) radio.SetFreqAM(f, true);
    else radio.SetFreq(f / 10, f % 10);
    wsTunedMs = millis();
    wsWaiting = true;
    return;
  }
  if (millis() - wsTunedMs < (wsAm ? 8 : 5)) return;
  wsWaiting = false;

  if (!wsAm) radio.getStatus(SStatus, USN, WAM, OStatus, BW, MStatus, CN);
  else radio.getStatusAM(SStatus, USN, WAM, OStatus, BW, MStatus, CN);

  wsFreq[wsDone] = f;
  long sv = (long)SStatus * 100 + 10875;   // Same dBuV conversion as /api/status
  wsLevel[wsDone] = (int16_t)(sv / 100);

  wsDone++;
  if (wsDone >= wsTotal) WebScanStop();
}

void handleRemoteScan() {
  if (webserver.method() == HTTP_GET) {
    String json;
    json.reserve(wsTotal * 14 + 120);
    json += "{\"active\":";
    json += wsActive ? "true" : "false";
    json += ",\"done\":" + String(wsDone);
    json += ",\"total\":" + String(wsTotal);
    json += ",\"am\":";
    json += wsAm ? "true" : "false";
    json += ",\"start\":" + String(wsStart);
    json += ",\"end\":" + String(wsEnd);
    json += ",\"step\":" + String(wsStep);
    json += ",\"points\":[";
    for (unsigned int i = 0; i < wsDone; i++) {
      if (i) json += ',';
      json += '[';
      json += String(wsFreq[i]);
      json += ',';
      json += String(wsLevel[i]);
      json += ']';
    }
    json += "]}";
    webserver.sendHeader("Cache-Control", "no-store");
    webserver.send(200, "application/json; charset=utf-8", json);
    return;
  }

  if (webserver.hasArg("stop")) {
    WebScanStop();
    webserver.send(200, "application/json; charset=utf-8", "{\"ok\":true}");
    return;
  }

  unsigned int start = (unsigned int)webserver.arg("start").toInt();
  unsigned int end = (unsigned int)webserver.arg("end").toInt();
  unsigned int step = (unsigned int)webserver.arg("step").toInt();
  bool am = webserver.arg("am") == "1" || start < 40000;
  if (!WebScanStart(start, end, step, am)) {
    webserver.send(400, "application/json; charset=utf-8", "{\"ok\":false,\"error\":\"invalid scan range or busy\"}");
    return;
  }
  webserver.send(200, "application/json; charset=utf-8", "{\"ok\":true}");
}
