#include "comms.h"
#include "constants.h"
#include "gui.h"
#include "preset_storage.h"
#include "webremote.h"
#include <WebServer.h>

extern mem presets[];

static const byte bands[] = {BAND_FM, BAND_OIRT, BAND_LW, BAND_MW, BAND_SW, BAND_AIR};
static const char* const bandNames[] = {"FM", "OIRT", "LW", "MW", "SW", "AIR"};

static int bandIndex(byte value) {
  for (size_t i = 0; i < sizeof(bands); ++i) if (bands[i] == value) return i;
  return -1;
}

static bool occupied(const mem& p) { return !(p.band == BAND_FM && p.frequency == EE_PRESETS_FREQUENCY); }

static String quote(const char* text, size_t limit) {
  String out = "\"";
  for (size_t i = 0; i < limit && text[i]; ++i) {
    uint8_t c = text[i];
    if (c == '"' || c == '\\') out += '\\';
    if (c < 32) out += ' '; else out += char(c);
  }
  return out + '"';
}

static uint32_t frequencyHz(const mem& p) {
  if (p.band == BAND_FM) return (p.frequency + ConverterSet * 100) * 10000u;
  if (p.band == BAND_OIRT) return p.frequency * 10000u;
  return p.frequency * 1000u + (p.demod == 255 ? 0 : p.fine * 10u);
}

static String presetJson(uint8_t slot) {
  const mem& p = presets[slot];
  const int index = bandIndex(p.band);
  String out;
  out.reserve(300);
  out = "{\"n\":" + String(slot) + ",\"occupied\":" + String(occupied(p) ? "true" : "false");
  out += ",\"revision\":" + String(PresetRevision(slot));
  out += ",\"band\":" + quote(index >= 0 ? bandNames[index] : "AM", 4);
  out += ",\"freq_hz\":" + String(frequencyHz(p));
  out += ",\"freq_khz\":" + String(frequencyHz(p) / 1000u);
  out += ",\"demod\":" + String(p.demod) + ",\"fine\":" + String(p.demod == 255 ? 0 : p.fine);
  out += ",\"bw\":" + String(p.bw) + ",\"stereo\":" + String(p.ms ? "true" : "false");
  out += ",\"pi\":" + quote(p.RDSPI, sizeof(p.RDSPI));
  out += ",\"ps\":" + quote(p.RDSPS, sizeof(p.RDSPS));
  out += ",\"name\":" + quote(PresetName(slot), PRESET_NAME_BYTES) + "}";
  return out;
}

static void error(int status, const char* message) {
  webserver.send(status, "application/json; charset=utf-8", "{\"ok\":false,\"error\":" + quote(message, 256) + "}");
}

void handleRemotePresets() {
  if (!PresetStorageReady()) { error(503, "台名存储无法读取，请检查设备日志"); return; }
  const bool all = webserver.arg("all") == "1";
  webserver.sendHeader("Cache-Control", "no-store");
  webserver.setContentLength(CONTENT_LENGTH_UNKNOWN);
  webserver.send(200, "application/json; charset=utf-8", "");
  webserver.sendContent("[");
  bool first = true;
  for (uint8_t i = 0; i < EE_PRESETS_CNT; ++i) {
    if (!all && (!occupied(presets[i]) || (presets[i].band == BAND_AIR && !AirBandAvailable()))) continue;
    if (!first) webserver.sendContent(",");
    first = false;
    webserver.sendContent(presetJson(i));
  }
  webserver.sendContent("]");
  webserver.sendContent("");
}

static void bandLimits(byte b, uint32_t& low, uint32_t& high) {
  switch (b) {
    // FM menu limits use 100 kHz units; stored FM presets use 10 kHz units.
    case BAND_FM: low = (LowEdgeSet * 10 + ConverterSet * 100) * 10000u; high = (HighEdgeSet * 10 + ConverterSet * 100) * 10000u; break;
    case BAND_OIRT: low = LowEdgeOIRTSet * 10000u; high = HighEdgeOIRTSet * 10000u; break;
    case BAND_LW: low = LWLowEdgeSet * 1000u; high = LWHighEdgeSet * 1000u; break;
    case BAND_MW: low = MWLowEdgeSet * 1000u; high = MWHighEdgeSet * 1000u; break;
    case BAND_SW: low = SWLowEdgeSet * 1000u; high = SWHighEdgeSet * 1000u; break;
    default: low = AIRLowEdgeSet * 1000u; high = AIRHighEdgeSet * 1000u; break;
  }
}

void handleRemotePresetOptions() {
  String out = "{\"name_characters\":" + String(PRESET_NAME_CHARACTERS) + ",\"bands\":[";
  for (size_t i = 0; i < sizeof(bands); ++i) {
    if (bands[i] == BAND_AIR && !AirBandAvailable()) continue;
    uint32_t low, high;
    bandLimits(bands[i], low, high);
    if (i) out += ',';
    out += "{\"band\":" + quote(bandNames[i], 4) + ",\"min_hz\":" + String(low) + ",\"max_hz\":" + String(high) + "}";
  }
  out += "]}";
  webserver.sendHeader("Cache-Control", "no-store");
  webserver.send(200, "application/json; charset=utf-8", out);
}

static bool unsignedNumber(const String& text, uint32_t& value) {
  if (!text.length() || text.length() > 10) return false;
  value = 0;
  for (size_t i = 0; i < text.length(); ++i) {
    if (text[i] < '0' || text[i] > '9') return false;
    const uint32_t digit = text[i] - '0';
    if (value > (UINT32_MAX - digit) / 10u) return false;
    value = value * 10u + digit;
  }
  return true;
}

void handleRemotePresetSave() {
  webserver.sendHeader("Cache-Control", "no-store");
  if (!PresetStorageReady()) { error(503, "台名存储无法读取，暂不能修改"); return; }
  uint32_t slot, revision;
  if (!unsignedNumber(webserver.arg("n"), slot) || slot >= EE_PRESETS_CNT ||
      !unsignedNumber(webserver.arg("revision"), revision)) {
    error(400, "槽位或版本无效，请刷新台表"); return;
  }
  if (revision != PresetRevision(slot)) { error(409, "此槽位已被修改，请刷新台表后重新编辑"); return; }
  if (webserver.arg("action") == "delete") {
    if (!DeletePresets(slot, slot)) { error(507, "删除未能保存，请重试并检查设备存储"); return; }
  } else {
    if (webserver.arg("action") != "save") { error(400, "操作无效"); return; }
    if (!webserver.hasArg("name")) { error(400, "缺少名称字段，留空请传入空字符串"); return; }
    const String name = webserver.arg("name");
    if (!ValidPresetName(name.c_str(), name.length())) { error(400, "名称最多16个字，且不能包含控制字符"); return; }
    int index = -1;
    for (size_t i = 0; i < sizeof(bands); ++i) if (webserver.arg("band") == bandNames[i]) index = i;
    uint32_t hz;
    if (index < 0 || (bands[index] == BAND_AIR && !AirBandAvailable()) || !unsignedNumber(webserver.arg("freq_hz"), hz)) {
      error(400, "波段或频率无效"); return;
    }
    const mem& previous = presets[slot];
    const byte b = bands[index];
    const bool sameBand = occupied(previous) && previous.band == b;
    mem value{};
    if (sameBand) value = previous; // Keep existing bandwidth/mode/PI when editing a name.
    else {
      value.band = b;
      value.bw = b < BAND_GAP ? 0 : 1;
      value.ms = true;
      value.demod = b == BAND_SW || b == BAND_AIR ? DEMOD_AM : 255;
    }
    uint32_t low, high;
    bandLimits(b, low, high);
    // Renaming a legacy slot outside today's configured tuning limits is still allowed.
    if ((!sameBand || hz != frequencyHz(previous)) && (hz < low || hz > high)) {
      error(400, "频率超出此波段当前设置的范围"); return;
    }
    const bool fine = (b == BAND_SW || b == BAND_AIR) &&
      (value.demod == DEMOD_USB || value.demod == DEMOD_LSB || value.demod == DEMOD_CW ||
       value.demod == DEMOD_RTTY || value.demod == DEMOD_PSK || (b == BAND_AIR && value.demod == DEMOD_NFM));
    const uint32_t step = b < BAND_GAP ? 10000 : fine ? 10 : 1000;
    if (!hz || hz % step) { error(400, "频率精度超出此预存台支持的步进"); return; }
    if (!sameBand || hz != frequencyHz(previous)) {
      memset(value.RDSPI, 0, sizeof(value.RDSPI));
      memset(value.RDSPS, 0, sizeof(value.RDSPS));
    }
    value.frequency = b < BAND_GAP ? hz / 10000u : hz / 1000u;
    if (b == BAND_FM) value.frequency -= ConverterSet * 100;
    value.fine = fine ? (hz % 1000u) / 10u : 0;
    if (!SavePreset(slot, value, name.c_str())) {
      error(507, "未能保存，原台表保持不变；请重试并检查设备存储"); return;
    }
  }
  webserver.send(200, "application/json; charset=utf-8", "{\"ok\":true,\"preset\":" + presetJson(slot) + "}");
}
