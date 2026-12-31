#include "Arduino.h"
#include "EEPROM.h"
#include "SPIFFS.h"
#include "web_context.h"
#include "constants.h"
#include "preset_storage.h"
#include "webremote.h"
#include <cassert>
#include <iostream>

SerialMock Serial;
EEPROMMock EEPROM;
SPIFFSMock SPIFFS;
WebServerMock webserver;
mem presets[EE_PRESETS_CNT];
int writeBudget = -1, commitMode = 0;
bool failOpen = false, corruptRead = false;
unsigned int ConverterSet = 0, LowEdgeSet = 875, HighEdgeSet = 1080, LowEdgeOIRTSet = 6500, HighEdgeOIRTSet = 7400;
unsigned int LWLowEdgeSet = 5, LWHighEdgeSet = 513, MWLowEdgeSet = 522, MWHighEdgeSet = 1791, SWLowEdgeSet = 1700, SWHighEdgeSet = 32766;
unsigned int AIRLowEdgeSet = 108000, AIRHighEdgeSet = 327100;
bool AirBandAvailable() { return true; }
bool CommitSettings(const char*, bool) {
  if (commitMode == 1) return false;
  if (commitMode == 2) throw 2; // Power loss after file verification, before NVS commit.
  EEPROM.disk = EEPROM.ram;
  if (commitMode == 3) throw 3; // Power loss after NVS commit, before HTTP response.
  return true;
}

static bool reboot() {
  EEPROM.ram = EEPROM.disk;
  for (int i = 0; i < EE_PRESETS_CNT; ++i) {
    mem p{};
    p.band = EEPROM.readByte(EE_PRESETS_BAND_START + i);
    p.bw = EEPROM.readByte(EE_PRESET_BW_START + i);
    p.ms = EEPROM.readByte(EE_PRESET_MS_START + i);
    byte d = EEPROM.readByte(EE_PRESET_DEMOD_START + i);
    p.demod = d >= 1 && d <= 9 ? d - 1 : 255;
    p.fine = EEPROM.readByte(EE_PRESET_FINE_START + i);
    p.frequency = EEPROM.readUInt(EE_PRESETS_FREQUENCY_START + i * 4);
    for (int j = 0; j < 5; ++j) p.RDSPI[j] = EEPROM.readByte(EE_PRESETS_RDSPI_START + i * 5 + j);
    for (int j = 0; j < 9; ++j) p.RDSPS[j] = EEPROM.readByte(EE_PRESETS_RDSPS_START + i * 9 + j);
    presets[i] = p;
  }
  return BeginPresetNames();
}

static void reset() {
  commitMode = 0; writeBudget = -1; failOpen = corruptRead = false;
  EEPROM = EEPROMMock{}; SPIFFS.files.clear();
  for (int i = 0; i < EE_PRESETS_CNT; ++i) {
    EEPROM.writeByte(EE_PRESETS_BAND_START + i, BAND_FM);
    EEPROM.writeByte(EE_PRESET_MS_START + i, 1);
  }
  EEPROM.disk = EEPROM.ram;
  assert(reboot());
}

static mem fm(unsigned frequency) {
  mem p{}; p.band = BAND_FM; p.frequency = frequency; p.ms = true; p.demod = 255;
  std::strcpy(p.RDSPI, "1234"); std::strcpy(p.RDSPS, "RDS");
  return p;
}

static void request(int slot, const char* hz, const char* name, const char* band = "FM") {
  webserver.args = {{"action", "save"}, {"n", String(slot)}, {"revision", String(PresetRevision(slot))},
                    {"band", band}, {"freq_hz", hz}, {"name", name}};
  handleRemotePresetSave();
}

int main() {
  // Local names must be tied to the exact band/frequency, not the last memory index.
  reset();
  assert(SavePreset(98, fm(10370), "最爱调频"));
  assert(std::string(FindPresetName(BAND_FM, 103700000)) == "最爱调频");
  assert(!*FindPresetName(BAND_FM, 103701000));
  assert(!*FindPresetName(BAND_OIRT, 103700000));
  assert(SavePreset(0, fm(10370), "同频另一台"));
  assert(!*FindPresetName(BAND_FM, 103700000)); // Ambiguous during manual tuning.
  assert(std::string(FindPresetName(BAND_FM, 103700000, 98)) == "最爱调频");
  assert(std::string(FindPresetName(BAND_FM, 103700000, 0)) == "同频另一台");
  assert(!*FindPresetName(BAND_FM, 103800000, 98)); // No stale alias after tuning away.
  assert(SavePreset(0, fm(10370), "最爱调频"));
  assert(std::string(FindPresetName(BAND_FM, 103700000)) == "最爱调频");
  assert(SavePreset(0, fm(10370), ""));
  assert(!*FindPresetName(BAND_FM, 103700000, 0)); // An explicitly unnamed memory stays unnamed.
  mem finePreset=fm(14200); finePreset.band=BAND_SW; finePreset.demod=DEMOD_USB; finePreset.fine=25;
  assert(SavePreset(1, finePreset, "短波"));
  assert(std::string(FindPresetName(BAND_SW, 14200250)) == "短波");
  assert(!*FindPresetName(BAND_SW, 14200000));
  assert(reboot() && std::string(FindPresetName(BAND_FM, 103700000, 98)) == "最爱调频");
  assert(DeletePresets(98,98) && !*FindPresetName(BAND_FM, 103700000));
  reset();
  // Old EEPROM-only slots need no file or storage migration.
  failOpen = true;
  assert(SavePreset(0, fm(9980), ""));
  assert(reboot() && presets[0].frequency == 9980);
  failOpen = false;
  assert(SavePreset(0, fm(9980), "上海交通广播"));
  const uint32_t originalRevision = PresetRevision(0);
  assert(reboot() && std::string(PresetName(0)) == "上海交通广播");
  assert(PresetRevision(0) == originalRevision);

  // Partial file writes, verification errors, and NVS failures retain both old values.
  for (int fault = 0; fault < 4; ++fault) {
    const auto disk = EEPROM.disk;
    if (fault == 0) failOpen = true;
    if (fault == 1) writeBudget = 100;
    if (fault == 2) corruptRead = true;
    if (fault == 3) commitMode = 1;
    EEPROM.writeByte(EE_BYTE_WIFI, 1); // Preserve other pending settings on rollback.
    assert(!SavePreset(0, fm(10170), "新名称"));
    assert(EEPROM.readByte(EE_BYTE_WIFI) == 1 && EEPROM.disk == disk);
    assert(PresetRevision(0) == originalRevision);
    failOpen = corruptRead = false; writeBudget = -1; commitMode = 0;
    // A later unrelated save must not accidentally persist the failed edit.
    assert(CommitSettings("other", false));
    assert(reboot() && presets[0].frequency == 9980 && std::string(PresetName(0)) == "上海交通广播");
  }
  for (int mode : {2, 3}) {
    commitMode = mode;
    try { SavePreset(0, fm(10170), "重启验证"); assert(false); } catch (int) {}
    commitMode = 0;
    assert(reboot());
    assert(presets[0].frequency == (mode == 2 ? 9980u : 10170u));
    assert(std::string(PresetName(0)) == (mode == 2 ? "上海交通广播" : "重启验证"));
  }
  assert(SavePreset(0, fm(10200), "")); // Physical/serial overwrite clears old custom name.
  assert(reboot() && std::string(PresetName(0)).empty());

  // Every slot, including 99, survives a reboot without enlarging the EEPROM blob.
  for (int i = 0; i < EE_PRESETS_CNT; ++i) assert(SavePreset(i, fm(8800 + i * 10), ("电台" + std::to_string(i + 1)).c_str()));
  assert(reboot());
  for (int i = 0; i < EE_PRESETS_CNT; ++i) assert(std::string(PresetName(i)) == "电台" + std::to_string(i + 1));
  assert(SPIFFS.files.size() == 2);
  commitMode = 1;
  assert(!DeletePresets(0, 98));
  commitMode = 0;
  assert(reboot() && presets[98].frequency != 0);
  assert(DeletePresets(0, 98));
  assert(reboot() && presets[98].frequency == 0 && !*PresetName(98));

  assert(!SavePreset(99, fm(9980), "越界"));
  assert(!DeletePresets(8, 2));
  assert(!ValidPresetName("\xE4\xB8", 2));
  assert(!ValidPresetName("\xC0\x80", 2));
  assert(!ValidPresetName("\xED\xA0\x80", 3));
  assert(!ValidPresetName("bad\0name", 8));
  std::string full; for (int i = 0; i < 16; ++i) full += "📻";
  assert(ValidPresetName(full.c_str(), full.size()));
  full += "台"; assert(!ValidPresetName(full.c_str(), full.size()));

  reset();
  handleRemotePresetOptions();
  assert(webserver.status == 200 && webserver.body.find("\"min_hz\":87500000") != std::string::npos);
  request(98, "99800000", "中文电台");
  assert(webserver.status == 200 && presets[98].frequency == 9980);
  assert(reboot() && std::string(PresetName(98)) == "中文电台");
  webserver.args.erase("name"); handleRemotePresetSave(); assert(webserver.status == 409); // Old revision.
  webserver.args["revision"] = String(PresetRevision(98)); handleRemotePresetSave(); assert(webserver.status == 400);
  request(98, "99800001", "精度错误"); assert(webserver.status == 400);
  request(98, "-99800000", "负数"); assert(webserver.status == 400);
  request(98, "42949672960", "溢出"); assert(webserver.status == 400);
  request(98, "109000000", "超范围"); assert(webserver.status == 400);
  request(99, "99800000", "越界"); assert(webserver.status == 400);
  request(98, "99800000", "一二三四五六七八九十一二三四五六七"); assert(webserver.status == 400);
  request(98, "99800000", "<b>台名</b>"); assert(webserver.status == 200);
  auto stale = webserver.args;
  request(98, "99800000", "新台名"); assert(webserver.status == 200);
  webserver.args = stale; handleRemotePresetSave(); assert(webserver.status == 409);
  commitMode = 1;
  request(98, "101700000", "存储失败"); assert(webserver.status == 507);
  commitMode = 0; assert(reboot() && presets[98].frequency == 9980);
  ConverterSet = 100;
  request(0, "199800000", "变频器"); assert(webserver.status == 200 && presets[0].frequency == 9980);
  ConverterSet = 0;
  auto ssb = fm(14200); ssb.band = BAND_SW; ssb.demod = DEMOD_USB; ssb.fine = 25; ssb.bw = 3;
  assert(SavePreset(1, ssb, "短波"));
  request(1, "14200250", "短波改名", "SW"); assert(webserver.status == 200);
  assert(presets[1].demod == DEMOD_USB && presets[1].fine == 25 && presets[1].bw == 3);
  assert(std::string(presets[1].RDSPI) == "1234");
  request(1, "14300250", "短波新频率", "SW"); assert(webserver.status == 200 && !*presets[1].RDSPI);
  webserver.args = {{"all", "1"}}; handleRemotePresets();
  assert(webserver.status == 200 && webserver.body.find("\"n\":98") != std::string::npos);
  assert(webserver.body.find("短波新频率") != std::string::npos);
  webserver.args = {{"action", "delete"}, {"n", "98"}, {"revision", String(PresetRevision(98))}};
  handleRemotePresetSave(); assert(webserver.status == 200);
  assert(reboot() && presets[98].frequency == 0 && !*PresetName(98));

  // Never silently fall back to an older name file or erase data on a mount error.
  failOpen = true;
  assert(!reboot());
  assert(!SavePreset(0, fm(9980), "blocked"));
  handleRemotePresets(); assert(webserver.status == 503);
  failOpen = false;
  assert(reboot());
  corruptRead = true; assert(!reboot()); corruptRead = false;
  // Factory reset invalidates file selection in the same commit as the empty slots.
  EEPROM.writeUInt(EE_UINT_PRESET_NAMES_MAGIC, 0);
  assert(CommitSettings("defaults", false));
  assert(reboot() && !*PresetName(0));
  std::cout << "Preset storage, power loss, UTF-8, 99 slots and HTTP validation passed\n";
}
