#include "comms.h"
#include "constants.h"
#include "cw.h"
#include "gui.h"
#include "rds.h"
#include "theme_editor.h"
#include "webremote.h"
#include "webremote_html.h"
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

void handleRemote() {
  webserver.sendHeader("Cache-Control", "no-store");
  webserver.send_P(200, "text/html; charset=utf-8", REMOTE_HTML);
}

// ---------------------------------------------------------------------------
// Secondary pages, styled after ATS Mini Pro's webStyleSheet() / webPage().
// ---------------------------------------------------------------------------

extern TFTPanel tft;

static const char REMOTE_SUB_CSS[] PROGMEM = R"CSS(
BODY{margin:0;padding:26px 12px;background:#070b12;color:#eaf2ff;
font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,sans-serif;}
H1{text-align:center;color:#2fe0ff;font-weight:600;letter-spacing:1px;}
A{color:#2fe0ff;text-decoration:none;}
A:hover{text-decoration:underline;}
TABLE{width:100%;max-width:560px;border:0;margin:16px auto;
border-collapse:separate;border-spacing:0 6px;}
TH,TD{padding:0.55em 0.7em;}
TH.HEADING{background:#1b2736;color:#2fe0ff;text-align:center;
border-radius:8px;letter-spacing:1px;font-size:0.95em;}
TD.LABEL{text-align:right;color:#b8c8db;width:40%;}
INPUT[type=text],INPUT[type=password],SELECT{width:95%;padding:0.5em;
background:#10202e;color:#eaf2ff;border:1px solid rgba(255,255,255,0.15);
border-radius:6px;box-sizing:border-box;}
INPUT[type=submit]{width:60%;padding:0.6em 0;background:#2fe0ff;color:#061018;
border:none;border-radius:8px;font-weight:600;letter-spacing:1px;cursor:pointer;}
INPUT[type=submit]:hover{background:#66ecff;}
INPUT[type=checkbox]{width:18px;height:18px;accent-color:#2fe0ff;}
.CENTER{text-align:center;}
.NAV{max-width:560px;margin:0 auto;text-align:center;font-size:0.9em;}
.NAV A{display:inline-block;margin:0 5px 8px;padding:5px 10px;background:#1b2736;border-radius:6px;}
.SMALLBTN{background:#10202e;color:#2fe0ff;border:1px solid rgba(47,224,255,.35);
border-radius:5px;padding:2px 9px;font-size:.82em;cursor:pointer;}
.SMALLBTN:hover{background:#2fe0ff;color:#061018;}
)CSS";

static String remotePageShell(const char *title, const String &body) {
  String out;
  out.reserve(body.length() + 700);
  out += F("<!DOCTYPE HTML><HTML><HEAD><META CHARSET='UTF-8'>"
           "<META NAME='viewport' CONTENT='width=device-width, initial-scale=1.0'>");
  out += "<TITLE>"; out += title; out += F("</TITLE><STYLE>");
  out += FPSTR(REMOTE_SUB_CSS);
  out += F("</STYLE></HEAD><BODY>");
  out += F("<DIV CLASS='NAV'><A HREF='/remote'>Radio</A>"
           "<A HREF='/memory'>Memories</A>"
           "<A HREF='/config'>WiFi Setup</A>"
           "<A HREF='/mcp'>MCP Control</A>"
           "<A HREF='/api/screenshot' TARGET='_BLANK' REL='noopener'>Screenshot</A>"
           "<A HREF='/' TARGET='_BLANK' REL='noopener'>Logbook</A></DIV>");
  out += body;
  out += F("</BODY></HTML>");
  return out;
}

void handleRemoteMemoryPage() {
  String items;
  items.reserve(EE_PRESETS_CNT * 110);
  items += F("<TR><TH COLSPAN=3 CLASS='HEADING'>Stored stations (99 slots)</TH></TR>");
  for (int i = 0; i < EE_PRESETS_CNT; i++) {
    const mem &p = presets[i];
    char slot[8];
    snprintf(slot, sizeof(slot), "%02d", i + 1);
    items += F("<TR><TD CLASS='LABEL' WIDTH='10%'>");
    items += slot;
    items += F("</TD><TD>");
    if (p.band == BAND_FM && p.frequency == EE_PRESETS_FREQUENCY) {
      items += F("&nbsp;---&nbsp;</TD><TD></TD></TR>");
      continue;
    }
    bool isFM;
    const char *bname = bandName(p.band, isFM);
    unsigned int kHz = presetFreqkHz(p);
    items += isFM ? String(kHz / 1000.0, 1) + " MHz " : String(kHz) + " kHz ";
    items += bname;
    items += F("</TD><TD><BUTTON CLASS='SMALLBTN' ONCLICK=\"memCmd('~MEM ");
    items += String(i);
    items += F("')\">Tune</BUTTON> <BUTTON CLASS='SMALLBTN' ONCLICK=\"memCmd('~DEL ");
    items += String(i);
    items += F("')\">Clear</BUTTON></TD></TR>");
  }
  String body = F("<H1>TEF6686 Memory</H1><TABLE COLUMNS=3>");
  body += items;
  body += F("</TABLE><SCRIPT>"
            "function memCmd(c){fetch('/api/cmd',{method:'POST',"
            "body:new URLSearchParams({cmd:c})}).then(function(r){"
            "if(r.ok)location.href=c.indexOf('~DEL ')===0?'/memory':'/remote'})}"
            "</SCRIPT>");
  webserver.sendHeader("Cache-Control", "no-store");
  webserver.send(200, "text/html; charset=utf-8", remotePageShell("TEF6686 Memory", body));
}

void handleRemoteConfigPage() {
  bool connected = (wifi && WiFi.status() == WL_CONNECTED);
  bool isFM;
  const char *bname = bandName(band, isFM);
  unsigned int kHz = (band == BAND_FM) ? (unsigned int)((frequency + ConverterSet * 100) * 10)
                     : (band == BAND_OIRT) ? (unsigned int)frequency_OIRT * 10
                     : (unsigned int)frequency_AM;
  String body = F("<H1>TEF6686 WiFi Setup</H1>");
  body += F("<TABLE COLUMNS=2><TR><TH COLSPAN=2 CLASS='HEADING'>WiFi Status</TH></TR>");
  body += F("<TR><TD CLASS='LABEL'>Mode</TD><TD>");
  body += connected ? "Station (connected)" : "Access Point (config portal)";
  body += F("</TD></TR><TR><TD CLASS='LABEL'>SSID</TD><TD>");
  body += jsonEscape(connected ? WiFi.SSID() : WiFi.softAPSSID(), 32);
  body += F("</TD></TR><TR><TD CLASS='LABEL'>IP Address</TD><TD>");
  body += connected ? WiFi.localIP().toString() : WiFi.softAPIP().toString();
  body += F("</TD></TR><TR><TD CLASS='LABEL'>MAC Address</TD><TD>");
  body += WiFi.macAddress();
  body += F("</TD></TR>");
  if (connected) {
    body += F("<TR><TD CLASS='LABEL'>Signal</TD><TD>");
    body += String(WiFi.RSSI()) + " dBm</TD></TR>";
  }
  body += F("<TR><TH COLSPAN=2 CLASS='HEADING'>Receiver</TH></TR>"
            "<TR><TD CLASS='LABEL'>Firmware</TD><TD>TEF6686 v300</TD></TR>"
            "<TR><TD CLASS='LABEL'>Band</TD><TD>");
  body += bname;
  body += F("</TD></TR><TR><TD CLASS='LABEL'>Frequency</TD><TD>");
  body += isFM ? String(kHz / 1000.0, 1) + " MHz" : String(kHz) + " kHz";
  body += F("</TD></TR><TR><TD CLASS='LABEL'>Signal / SNR</TD><TD>");
  body += String(SStatus / 10 + 10) + " dBuV / " + String(USN) + " dB</TD></TR>";
  body += F("<TR><TH COLSPAN=2 CLASS='HEADING'>Change Network</TH></TR>"
            "<TR><TD CLASS='LABEL'>Configuration</TD><TD>");
  if (connected) {
    body += F("Press <B>MODE</B> on the receiver, open <B>Settings &rarr; WiFi Setup</B>, "
              "then connect to the <B>TEF_&lt;chipid&gt;</B> access point to change SSID / password.");
  } else {
    body += F("<A HREF='/'>Open the WiFi configuration portal &rarr;</A>");
  }
  body += F("</TD></TR></TABLE>");
  webserver.sendHeader("Cache-Control", "no-store");
  webserver.send(200, "text/html; charset=utf-8", remotePageShell("TEF6686 WiFi Setup", body));
}

void handleRemoteMcpPage() {
  String ip = WiFi.localIP().toString();
  String body;
  body.reserve(2600);
  body += F("<H1>Agent Control &middot; MCP</H1>"
            "<P CLASS='CENTER'>Drive this TEF6686 receiver from an AI agent through its local HTTP API. "
            "The skill file below documents every endpoint and command.</P>"
            "<H2>1 &middot; Paste this into your agent</H2>"
            "<DIV CLASS='CENTER'><PRE CLASS='MCPCODE' ID='prompt'></PRE>"
            "<BUTTON CLASS='SMALLBTN' ONCLICK=\"copyPrompt(this)\">Copy prompt</BUTTON> "
            "<A CLASS='SMALLBTN' HREF='/SKILL.md' TARGET='_BLANK'>Open SKILL.md</A></DIV>"
            "<H2>2 &middot; Local HTTP API</H2>"
            "<TABLE COLUMNS=2>"
            "<TR><TH COLSPAN=2 CLASS='HEADING'>Endpoints</TH></TR>"
            "<TR><TD CLASS='LABEL'>GET /api/status</TD><TD>Full receiver status (JSON)</TD></TR>"
            "<TR><TD CLASS='LABEL'>GET /api/presets</TD><TD>99 memory slots (JSON)</TD></TR>"
            "<TR><TD CLASS='LABEL'>POST /api/cmd</TD><TD>Form field <CODE>cmd=</CODE>, e.g. <CODE>T99800</CODE>, <CODE>~MEM 0</CODE></TD></TR>"
            "<TR><TD CLASS='LABEL'>POST / GET /api/scan</TD><TD>Spectrum sweep: <CODE>start,end,step,am</CODE>, <CODE>stop=1</CODE>, GET for points</TD></TR>"
            "<TR><TD CLASS='LABEL'>GET /api/screenshot</TD><TD>Current TFT screen as BMP</TD></TR>"
            "</TABLE>"
            "<P CLASS='CENTER'><A HREF='/remote'>&larr; Radio</A> &nbsp; "
            "<A HREF='/SKILL.md' TARGET='_BLANK'>SKILL.md</A> &nbsp; "
            "<A HREF='/config'>Network setup</A></P>"
            "<STYLE>.MCPCODE{background:#0a141e;border:1px solid rgba(47,224,255,.25);border-radius:10px;"
            "padding:14px;color:#eaf2ff;white-space:pre-wrap;word-break:break-word;"
            "font-family:ui-monospace,Menlo,monospace;font-size:.86rem;max-width:560px;margin:10px auto;text-align:left}</STYLE>"
            "<SCRIPT>"
            "var host=window.location.host,ip=window.location.hostname;"
            "document.getElementById('prompt').textContent="
            "'You can control my physical TEF6686 radio receiver through its HTTP API. "
            "Read the skill instructions at '+window.location.protocol+'//'+host+'/SKILL.md and follow them. "
            "The receiver is reachable at '+ip+'. Start by calling GET /api/status, then help me tune / set volume / manage memories.';"
            "function copyPrompt(b){var t=document.getElementById('prompt').textContent;"
            "function ok(){var s=b.textContent;b.textContent='Copied!';setTimeout(function(){b.textContent=s},1500)}"
            "if(navigator.clipboard&&navigator.clipboard.writeText)navigator.clipboard.writeText(t).then(ok).catch(fb);else fb();"
            "function fb(){var e=document.createElement('textarea');e.value=t;e.style.opacity='0';"
            "document.body.appendChild(e);e.select();try{document.execCommand('copy');ok()}catch(x){alert('Copy failed')}"
            "document.body.removeChild(e)}}"
            "</SCRIPT>");
  webserver.sendHeader("Cache-Control", "no-store");
  webserver.send(200, "text/html; charset=utf-8", remotePageShell("TEF6686 Agent Control", body));
}

void handleRemoteSkill() {
  static const char SKILL[] PROGMEM = R"MD(
# TEF6686 Receiver HTTP API

Base URL: http://<device-ip>  (the remote UI is at /remote)

## Endpoints
- GET  /api/status  — JSON status: band, freq_khz, freq_hz, demod, signal (dBuV*10),
  usn, bw_raw, volume_db, muted, ps, rt, rds, stereo, memorypos, wifi_ip, etc.
- GET  /api/presets — JSON array of occupied memory slots: n (0..98), band, freq_khz, ps.
- POST /api/cmd     — application/x-www-form-urlencoded body `cmd=<command>`.
- POST /api/scan    — start sweep: start,end,step,am (start/end/step in 10x kHz for FM/OIRT,
  kHz for AM); `stop=1` stops. GET /api/scan returns active/done/total/points [[freq, dBuV*10],...].
- GET  /api/screenshot — BMP image of the device TFT screen.

## Commands (POST /api/cmd)
- T<freq>       tune: 10x kHz for FM/OIRT (e.g. T99800 = 99.8 MHz), kHz for AM/LW/MW/SW/AIR
- ~TUNE <khz> <fine>  tune AM/SSB with fine Hz/10
- B0/B1/B2      band down / up / FM; A0..A3, D0..D2, G00..G11, H0/H1, I<n>, J0/J1, K<n>, Z0..Z3
- ~BAND <name>  FM / OIRT / LW / MW / SW / AIR
- ~DEMOD <n>    set demodulation mode
- ~BWAM <n>     set AM bandwidth
- ~MEM <n>      recall memory slot n (0..98)
- ~SAVE <n>     store current frequency into slot n
- ~DEL <n>      clear slot n
- ~SET <key> <value>  keys: agc_fast, contrast, cw_pitch, cw_reverse, eontaswitch,
  finestep, nr, rds_filter, rds_pierrors, rtbuffer, rtty_mode, rtty_reverse, sam_side,
  showclock, showmodulation, showrdserrors, softmuteam, softmutefm, theme, touchrotating

## Example
curl -d 'cmd=T99800' http://<device-ip>/api/cmd
curl http://<device-ip>/api/status
)MD";
  webserver.sendHeader("Cache-Control", "no-store");
  webserver.send_P(200, "text/plain; charset=utf-8", SKILL);
}

// GET /api/screenshot — stream the TFT framebuffer as a 16-bit RGB565 BMP (BI_BITFIELDS),
// one row at a time so no large heap buffer is needed.
void handleRemoteScreenshot() {
  int w = tft.width(), h = tft.height();
  if (w <= 0 || h <= 0 || w > 1024 || h > 1024) {
    webserver.send(503, "application/json; charset=utf-8", "{\"error\":\"screenshot unavailable\"}");
    return;
  }
  uint32_t stride = ((uint32_t)w * 2 + 3) & ~3u;
  uint32_t data = stride * h;
  uint32_t head = 66;
  uint8_t hdr[66];
  memset(hdr, 0, sizeof(hdr));
  auto put32 = [&](int at, uint32_t v) {
    hdr[at] = v; hdr[at + 1] = v >> 8; hdr[at + 2] = v >> 16; hdr[at + 3] = v >> 24;
  };
  hdr[0] = 'B'; hdr[1] = 'M';
  put32(2, head + data);
  put32(10, head);
  put32(14, 40);
  put32(18, (uint32_t)w);
  put32(22, (uint32_t)(-(int32_t)h));  // negative height: rows top-down
  hdr[26] = 1; hdr[28] = 16;
  put32(30, 3);                         // BI_BITFIELDS
  put32(34, data);
  put32(54, 0xF800); put32(58, 0x07E0); put32(62, 0x001F);

  uint16_t *row = (uint16_t *)malloc(stride);
  if (!row) {
    webserver.send(503, "application/json; charset=utf-8", "{\"error\":\"out of memory\"}");
    return;
  }
  const uint8_t pad[4] = {0, 0, 0, 0};
  webserver.sendHeader("Content-Disposition", "inline; filename=\"tef6686.bmp\"");
  webserver.sendHeader("Cache-Control", "no-store");
  webserver.setContentLength(head + data);
  webserver.send(200, "image/bmp", "");
  webserver.sendContent((const char *)hdr, sizeof(hdr));
  for (int y = 0; y < h; y++) {
    tft.readRect(0, y, w, 1, row);
    webserver.sendContent((const char *)row, (size_t)w * 2);
    if (stride > (uint32_t)w * 2)
      webserver.sendContent((const char *)pad, stride - (uint32_t)w * 2);
  }
  free(row);
}
