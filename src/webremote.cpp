#include "comms.h"
#include "constants.h"
#include "cw.h"
#include "gui.h"
#include "rds.h"
#include "theme_editor.h"
#include "webremote.h"
#include "webremote_html.h"
#include "webremote_stations.h"
#include <WebServer.h>

// Built-in phone remote. No login is required: the page is only reachable on the local
// Wi-Fi / phone hotspot (the firmware's UDP 9031 control is unauthenticated too), and
// XDRGTK_key remains in place for the XDR-GTK TCP 7373 clients. Commands are queued
// for XDRGTKRoutine() via WebRemoteCommand(), so all tuning logic stays in one place.

extern mem presets[];

static int _webAntenna = 0;

static String jsonEscape(const String &in, size_t limit) {
  String out;
  size_t n = in.length() < limit ? in.length() : limit;
  out.reserve(n + 8);
  for (size_t i = 0; i < n; i++) {
    char c = in.charAt(i);
    if (c == '"' || c == '\\') { out += '\\'; out += c; }
    else if (c == '\n') { out += "\\n"; }
    else if ((unsigned char)c < 0x20) out += ' ';
    else out += c;
  }
  return out;
}

static const char *bandName(byte b, bool &isFM) {
  switch (b) {
    case BAND_FM:   isFM = true;  return "FM";
    case BAND_OIRT: isFM = true;  return "OIRT";
    case BAND_LW:   isFM = false; return "LW";
    case BAND_MW:   isFM = false; return "MW";
    case BAND_SW:   isFM = false; return "SW";
    case BAND_AIR:  isFM = false; return "AIR";
    default:        isFM = false; return "AM";
  }
}

static int agcLevel(bool fm) {
  int v = fm ? fmagc : amagc;
  if (fm) {
    if (v >= 91) return 0;
    if (v >= 89) return 1;
    if (v >= 86) return 2;
    return 3;
  }
  if (v >= 101) return 0;
  if (v >= 98) return 1;
  if (v >= 95) return 2;
  return 3;
}

static unsigned int presetFreqkHz(const mem &p) {
  if (p.band == BAND_FM) return (unsigned int)((p.frequency + ConverterSet * 100) * 10);
  if (p.band == BAND_OIRT) return p.frequency * 10;
  return p.frequency;
}

void handleRemoteStatus() {
  bool isFM;
  const char *bname = bandName(band, isFM);
  unsigned int kHz;
  if (band == BAND_FM) {
    kHz = (frequency + ConverterSet * 100) * 10 + radio.getKHz(frequency);
  } else if (band == BAND_OIRT) {
    kHz = frequency_OIRT * 10 + radio.getKHz(frequency_OIRT);
  } else {
    kHz = (band == BAND_AIR) ? frequency_AIR : frequency_AM;
  }

  // Same dBuV figure that the XDR-GTK status line reports
  long sv = (long)SStatus * 100 + 10875;
  int frac = (int)((sv / 100) % 10);
  if (frac < 0) frac = -frac;
  char signal[16];
  snprintf(signal, sizeof(signal), "%ld.%d", sv / 1000, frac);

  const char *stereoMode = WebRemoteMPX() ? "mpx" : (StereoToggle ? "stereo" : "mono");
  int deem = DeEmphasis;                   // 0 = auto, 1 = 50 us, 2 = 75 us

  bool ssb = SSBActive();
  bool fineActive = FineActive();
  bool airFine = AirFineMode();
  byte demod = band > BAND_GAP ? Demod() : 0;
  const char *dname = band > BAND_GAP && demod <= DEMOD_PSK ? DemodNames[demod] : "FM";
  unsigned long freqHz = (unsigned long)kHz * 1000UL + (fineActive || airFine ? (unsigned long)radio.fine * 10UL : 0UL);

  String json;
  json.reserve(1300);
  json += "{\"freq_khz\":" + String(kHz);
  json += ",\"band\":\"" + String(bname) + "\"";
  json += ",\"band_id\":" + String(band);
  json += ",\"air_available\":" + String(AirBandAvailable() ? "true" : "false");
  json += ",\"signal\":" + String(signal);
  json += ",\"sstatus\":" + String(SStatus);
  json += ",\"wam\":" + String(WAM);
  json += ",\"usn\":" + String(USN);
  json += ",\"bw_raw\":" + String(BW);
  json += ",\"cn\":" + String(CN);
  json += ",\"ostatus\":" + String(OStatus);
  json += ",\"stereo\":" + String((isFM && StereoToggle && Stereostatus) ? "true" : "false");
  json += ",\"stereo_mode\":\"" + String(stereoMode) + "\"";
  json += ",\"rds\":" + String((isFM && RDSstatus) ? "true" : "false");
  json += ",\"ps\":\"" + jsonEscape(radio.rds.stationName, 16) + "\"";
  json += ",\"rt\":\"" + jsonEscape(radio.rds.stationText, 96) + "\"";
  json += ",\"pty\":\"" + jsonEscape(radio.rds.stationType, 18) + "\"";
  json += ",\"pi\":\"" + jsonEscape(String(radio.rds.picode), 7) + "\"";
  json += ",\"tp\":" + String(radio.rds.hasTP ? "true" : "false");
  json += ",\"ta\":" + String(radio.rds.hasTA ? "true" : "false");
  json += ",\"muted\":" + String(XDRMute ? "true" : "false");
  json += ",\"volume_db\":" + String((int)VolSet);
  json += ",\"volume_min\":" + String(VOL_MIN);
  json += ",\"volume_max\":" + String(VOL_MAX);
  json += ",\"bandwidth\":" + String(isFM ? FMWidths[BWset] : 0U);
  json += ",\"bw_set\":" + String(BWset);
  json += ",\"agc\":" + String(agcLevel(isFM));
  json += ",\"agc_value\":" + String(isFM ? fmagc : amagc);
  json += ",\"deemphasis\":" + String(deem);
  json += ",\"ims\":" + String(iMSset ? "true" : "false");
  json += ",\"eq\":" + String(EQset ? "true" : "false");
  json += ",\"squelch_mode\":" + String(SquelchMode());
  json += ",\"squelch_level\":" + String(squelchlevel);
  json += ",\"squelch\":" + String(Squelch / 10);
  json += ",\"usesquelch\":" + String(usesquelch ? "true" : "false");
  json += ",\"autosquelch\":" + String(autosquelch ? "true" : "false");
  json += ",\"fixedsquelch\":" + String(fixedsquelch ? "true" : "false");
  json += ",\"dx_scan\":" + String(scandxmode ? "true" : "false");
  json += ",\"scan_sens\":" + String(fmscansens);
  json += ",\"scan_hold\":" + String(scanhold);
  json += ",\"af\":" + String(af);
  json += ",\"antenna\":" + String(_webAntenna);
  json += ",\"memorypos\":" + String(memorypos);
  json += ",\"tunemode\":" + String(tunemode);
  // SSB, CW, RTTY, PSK31 and SAM state (all settings of the firmware's bandwidth selector)
  json += ",\"demod\":" + String(demod);
  json += ",\"demod_name\":\"" + String(dname) + "\"";
  json += ",\"ssb_active\":" + String(ssb ? "true" : "false");
  json += ",\"text_active\":" + String(TextActive() ? "true" : "false");
  json += ",\"text_shown\":" + String(TextShown() ? "true" : "false");
  json += ",\"has_tone_filter\":" + String(radio.hasToneFilter() ? "true" : "false");
  json += ",\"has_sam\":" + String(radio.hasSAM() ? "true" : "false");
  json += ",\"fine_active\":" + String(fineActive ? "true" : "false");
  json += ",\"air_fine_mode\":" + String(airFine ? "true" : "false");
  json += ",\"ten_hz_active\":" + String(TenHzActive() ? "true" : "false");
  json += ",\"fine_hz\":" + String(fineActive || airFine ? radio.fine * 10 : 0);
  json += ",\"freq_hz\":" + String(freqHz);
  json += ",\"bw_am_set\":" + String(band > BAND_GAP ? BWset : 0);
  json += ",\"bw_am_label\":\"" + String(band > BAND_GAP ? BWLabelAM(BWset) : "") + "\"";
  json += ",\"bw_am_choices\":\"" + (band > BAND_GAP ? WebRemoteBWChoices() : String("")) + "\"";
  json += ",\"agc_fast\":" + String(agcFast ? "true" : "false");
  json += ",\"nr\":" + String(radio.nr ? "true" : "false");
  json += ",\"cw_pitch\":" + String(radio.cwPitch);
  json += ",\"cw_reverse\":" + String(radio.cwReverse ? "true" : "false");
  json += ",\"rtty_reverse\":" + String(rttyReverse ? "true" : "false");
  json += ",\"rtty_mode\":" + String(rttyMode);
  json += ",\"rtty_shift\":" + String(radio.rttyShift);
  json += ",\"sam_side\":" + String(radio.samSide);
  json += ",\"finestep\":" + String(finestep ? "true" : "false");
  json += ",\"decoded\":\"" + jsonEscape(CWDecodedText(), 240) + "\"";
  json += ",\"decode_details\":\"" + jsonEscape(CWDetailsText(), 80) + "\"";
  // Audio details that have no XDR-GTK equivalent
  json += ",\"softmutefm\":" + String(softmutefm ? "true" : "false");
  json += ",\"softmuteam\":" + String(softmuteam ? "true" : "false");
  json += ",\"fmnb\":" + String(fmnb);
  json += ",\"amnb\":" + String(amnb);
  json += ",\"highcutlevel\":" + String(HighCutLevel);
  json += ",\"highcutoffset\":" + String(HighCutOffset);
  json += ",\"stereolevel\":" + String(StereoLevel);
  json += ",\"audiofeedback\":" + String(audiofeedback);
  // RDS behaviour
  json += ",\"rds_filter\":" + String(radio.rds.filter ? "true" : "false");
  json += ",\"rds_pierrors\":" + String(radio.rds.pierrors ? "true" : "false");
  json += ",\"rtbuffer\":" + String(radio.rds.rtbuffer ? "true" : "false");
  json += ",\"eontaswitch\":" + String(eontaswitch ? "true" : "false");
  json += ",\"showlongps\":" + String(showlongps);
  json += ",\"showrdserrors\":" + String(showrdserrors ? "true" : "false");
  // Display settings
  json += ",\"contrast\":" + String(ContrastSet);
  json += ",\"theme_id\":" + String(ThemeShown());
  json += ",\"theme_name\":\"" + jsonEscape(ThemeName(ThemeShown()), 32) + "\"";
  json += ",\"screensaver\":" + String(screensaverset);
  json += ",\"showmodulation\":" + String(showmodulation ? "true" : "false");
  json += ",\"unit\":" + String(unit);
  json += ",\"showclock\":" + String(showclock ? "true" : "false");
  json += ",\"touchrotating\":" + String(touchrotating ? "true" : "false");
  json += ",\"batteryoptions\":" + String(batteryoptions);
  // Connectivity and clock
  json += ",\"wifi_active\":" + String((wifi && WiFi.status() == WL_CONNECTED) ? "true" : "false");
  json += ",\"wifi_ip\":\"" + (wifi && WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : String("")) + "\"";
  json += ",\"wifi_rssi\":" + String((wifi && WiFi.status() == WL_CONNECTED) ? WiFi.RSSI() : 0);
  json += ",\"ntp_updated\":" + String(NTPupdated ? "true" : "false");
  json += ",\"clock\":\"" + jsonEscape(rds_clock, 8) + "\"";
  json += ",\"utc_offset\":\"" + jsonEscape(UTCoffsetText(NTPupdated ? NTPoffsetSeconds() : radio.rds.offset), 12) + "\"";
  json += "}";
  webserver.send(200, "application/json; charset=utf-8", json);
}

void handleRemotePresets() {
  String out = "[";
  bool first = true;
  for (int i = 0; i < EE_PRESETS_CNT; i++) {
    if (presets[i].band == BAND_FM && presets[i].frequency == EE_PRESETS_FREQUENCY) continue;
    if (presets[i].band == BAND_AIR && !AirBandAvailable()) continue;
    if (!first) out += ",";
    first = false;
    bool fm;
    const char *bname = bandName(presets[i].band, fm);
    byte d = presets[i].demod;
    out += "{\"n\":" + String(i) + ",\"band\":\"" + String(bname)
        + "\",\"freq_khz\":" + String(presetFreqkHz(presets[i]))
        + ",\"demod\":" + String(d)
        + ",\"fine\":" + String(d == 255 ? 0 : presets[i].fine)
        + ",\"ps\":\"" + jsonEscape(String(presets[i].RDSPS), 9) + "\"}";
  }
  out += "]";
  webserver.send(200, "application/json; charset=utf-8", out);
}

void handleRemoteCmd() {
  String cmd = webserver.arg("cmd");
  if (!WebRemoteCommand(cmd)) {
    webserver.send(400, "application/json; charset=utf-8", "{\"ok\":false,\"error\":\"invalid command\"}");
    return;
  }
  if (cmd.length() == 2 && cmd.charAt(0) == 'Z') _webAntenna = cmd.charAt(1) - '0';
  webserver.send(200, "application/json; charset=utf-8", "{\"ok\":true}");
}

void handleRemoteStations() {
  String json;
  json.reserve(24000);
  json += "{\"cities\":[";
  for (int i = 0; i < 13; i++) {
    if (i) json += ',';
    json += '"';
    json += jsonEscape(String(REMOTE_STATION_CITIES[i]), 16);
    json += '"';
  }
  json += "],\"stations\":[";
  for (int i = 0; i < REMOTE_STATIONS_COUNT; i++) {
    if (i) json += ',';
    json += "{\"f\":" + String(REMOTE_STATIONS[i].f10)
         + ",\"c\":" + String(REMOTE_STATIONS[i].city)
         + ",\"w\":\"" + jsonEscape(String(REMOTE_STATIONS[i].where), 24)
         + "\",\"n\":\"" + jsonEscape(String(REMOTE_STATIONS[i].name), 64) + "\"}";
  }
  json += "]}";
  webserver.sendHeader("Cache-Control", "public, max-age=86400");
  webserver.send(200, "application/json; charset=utf-8", json);
}

void handleRemote() {
  webserver.sendHeader("Cache-Control", "no-store");
  webserver.send_P(200, "text/html; charset=utf-8", REMOTE_HTML);
}
