#include <Arduino.h>
#include <EEPROM.h>
#include <SPIFFS.h>
#include <stdlib.h>
#include <string.h>
#include "constants.h"
#include "preset_storage.h"
#include "settings_storage.h"

extern mem presets[];

// The EEPROM blob is the commit point for both the original 99 slots and names.
// Write/verify the inactive file first, then commit its generation with the slot.
// A power cut before that commit leaves the old file selected; afterwards the
// new file is complete. Never truncate the currently selected file.
static constexpr uint32_t NAME_MAGIC = 0x314D4E50; // PNM1
static char names[EE_PRESETS_CNT][PRESET_NAME_BYTES + 1];
static bool ready = false;
struct NameHeader { uint32_t magic, generation, checksum; };

static uint32_t checksum(uint32_t hash, const void* data, size_t size) {
  const uint8_t* bytes = static_cast<const uint8_t*>(data);
  while (size--) hash = (hash ^ *bytes++) * 16777619u;
  return hash;
}

bool ValidPresetName(const char* name, size_t length) {
  if (!name || length > PRESET_NAME_BYTES) return false;
  size_t characters = 0;
  for (size_t i = 0; i < length;) {
    uint8_t c = static_cast<uint8_t>(name[i++]);
    uint32_t code = c, minimum = 0;
    unsigned continuation = 0;
    if (c >= 0xC2 && c <= 0xDF) { code = c & 31; continuation = 1; minimum = 0x80; }
    else if (c >= 0xE0 && c <= 0xEF) { code = c & 15; continuation = 2; minimum = 0x800; }
    else if (c >= 0xF0 && c <= 0xF4) { code = c & 7; continuation = 3; minimum = 0x10000; }
    else if (c >= 0x80) return false;
    if (i + continuation > length) return false;
    while (continuation--) {
      c = static_cast<uint8_t>(name[i++]);
      if ((c & 0xC0) != 0x80) return false;
      code = (code << 6) | (c & 63);
    }
    if (code < minimum || code < 0x20 || (code >= 0x7F && code <= 0x9F) ||
        (code >= 0xD800 && code <= 0xDFFF) || code > 0x10FFFF ||
        ++characters > PRESET_NAME_CHARACTERS) return false;
  }
  return true;
}

static const char* namePath(uint32_t generation) {
  return generation & 1 ? "/preset-names-b.bin" : "/preset-names-a.bin";
}

void ResetPresetNamesCache() { memset(names, 0, sizeof(names)); ready = true; }
bool PresetStorageReady() { return ready; }
const char* PresetName(uint8_t slot) { return ready && slot < EE_PRESETS_CNT ? names[slot] : ""; }

const char* FindPresetName(uint8_t band, uint32_t tunerHz, int preferredSlot) {
  if (!ready) return "";
  const auto matches = [band, tunerHz](int slot) {
    const mem& p = presets[slot];
    if (p.band != band || (p.band == BAND_FM && p.frequency == EE_PRESETS_FREQUENCY)) return false;
    const uint32_t hz = (band == BAND_FM || band == BAND_OIRT) ? p.frequency * 10000u :
                        p.frequency * 1000u + (p.demod == 255 ? 0u : p.fine * 10u);
    return hz == tunerHz;
  };
  if (preferredSlot >= 0 && preferredSlot < EE_PRESETS_CNT && matches(preferredSlot)) return names[preferredSlot];
  const char* result = "";
  for (int i = 0; i < EE_PRESETS_CNT; ++i) {
    if (!names[i][0] || !matches(i)) continue;
    if (*result && strcmp(result, names[i]) != 0) return ""; // Same frequency, different saved stations: do not guess.
    result = names[i];
  }
  return result;
}

bool BeginPresetNames() {
  ResetPresetNamesCache();
  if (EEPROM.readUInt(EE_UINT_PRESET_NAMES_MAGIC) != NAME_MAGIC) return true;
  const uint32_t generation = EEPROM.readUInt(EE_UINT_PRESET_NAMES_VERSION);
  fs::File file = SPIFFS.open(namePath(generation), "r");
  NameHeader header{};
  ready = file && file.size() == sizeof(header) + sizeof(names) &&
          file.read(reinterpret_cast<uint8_t*>(&header), sizeof(header)) == sizeof(header) &&
          header.magic == NAME_MAGIC && header.generation == generation &&
          file.read(reinterpret_cast<uint8_t*>(names), sizeof(names)) == sizeof(names);
  file.close();
  if (ready) ready = checksum(2166136261u, names, sizeof(names)) == header.checksum;
  for (size_t i = 0; ready && i < EE_PRESETS_CNT; ++i) {
    size_t length = strnlen(names[i], sizeof(names[i]));
    ready = ValidPresetName(names[i], length);
  }
  if (!ready) {
    memset(names, 0, sizeof(names));
    Serial.println("[presets] Selected name file unavailable/corrupt; editing disabled to protect saved names");
  }
  return ready;
}

static void writePreset(uint8_t slot, const mem& p) {
  EEPROM.writeByte(EE_PRESETS_BAND_START + slot, p.band);
  EEPROM.writeByte(EE_PRESET_BW_START + slot, p.bw);
  EEPROM.writeByte(EE_PRESET_MS_START + slot, p.ms);
  EEPROM.writeByte(EE_PRESET_DEMOD_START + slot, p.demod == 255 ? 0 : p.demod + 1);
  EEPROM.writeByte(EE_PRESET_FINE_START + slot, p.fine);
  EEPROM.writeUInt(EE_PRESETS_FREQUENCY_START + slot * 4, p.frequency);
  for (size_t i = 0; i < sizeof(p.RDSPI); ++i) EEPROM.writeByte(EE_PRESETS_RDSPI_START + slot * 5 + i, p.RDSPI[i]);
  for (size_t i = 0; i < sizeof(p.RDSPS); ++i) EEPROM.writeByte(EE_PRESETS_RDSPS_START + slot * 9 + i, p.RDSPS[i]);
}

uint32_t PresetRevision(uint8_t slot) {
  if (slot >= EE_PRESETS_CNT) return 0;
  // Hash explicit fields, never padding in the C++ struct. Used for stale-edit detection.
  const mem& p = presets[slot];
  const uint8_t fields[] = {p.band, p.bw, uint8_t(p.ms), p.demod, p.fine,
                           uint8_t(p.frequency), uint8_t(p.frequency >> 8),
                           uint8_t(p.frequency >> 16), uint8_t(p.frequency >> 24)};
  uint32_t hash = checksum(2166136261u, fields, sizeof(fields));
  hash = checksum(hash, p.RDSPI, sizeof(p.RDSPI));
  hash = checksum(hash, p.RDSPS, sizeof(p.RDSPS));
  return checksum(hash, PresetName(slot), strlen(PresetName(slot)));
}

static bool stageNames(uint8_t first, uint8_t last, const char* replacement, uint32_t generation) {
  char row[PRESET_NAME_BYTES + 1] = {};
  memcpy(row, replacement, strlen(replacement));
  NameHeader header{NAME_MAGIC, generation, 2166136261u};
  for (int i = 0; i < EE_PRESETS_CNT; ++i)
    header.checksum = checksum(header.checksum, i >= first && i <= last ? row : names[i], sizeof(row));
  fs::File file = SPIFFS.open(namePath(generation), "w");
  if (!file) return false;
  bool ok = file.write(reinterpret_cast<const uint8_t*>(&header), sizeof(header)) == sizeof(header);
  for (int i = 0; ok && i < EE_PRESETS_CNT; ++i)
    ok = file.write(reinterpret_cast<const uint8_t*>(i >= first && i <= last ? row : names[i]), sizeof(row)) == sizeof(row);
  file.flush();
  file.close();
  if (!ok) return false;
  file = SPIFFS.open(namePath(generation), "r");
  NameHeader verified{};
  ok = file && file.size() == sizeof(header) + sizeof(names) &&
       file.read(reinterpret_cast<uint8_t*>(&verified), sizeof(verified)) == sizeof(verified) &&
       memcmp(&header, &verified, sizeof(header)) == 0;
  char readback[sizeof(row)];
  for (int i = 0; ok && i < EE_PRESETS_CNT; ++i)
    ok = file.read(reinterpret_cast<uint8_t*>(readback), sizeof(readback)) == sizeof(readback) &&
         memcmp(readback, i >= first && i <= last ? row : names[i], sizeof(row)) == 0;
  file.close();
  return ok;
}

static bool update(uint8_t first, uint8_t last, const mem& value, const char* name) {
  if (!ready || first > last || last >= EE_PRESETS_CNT ||
      !ValidPresetName(name, strnlen(name, PRESET_NAME_BYTES + 1))) return false;
  uint8_t* before = static_cast<uint8_t*>(malloc(EE_TOTAL_CNT));
  if (!before) return false;
  for (size_t i = 0; i < EE_TOTAL_CNT; ++i) before[i] = EEPROM.readByte(i);
  bool namesChanged = false;
  for (int i = first; i <= last; ++i) if (strcmp(names[i], name)) namesChanged = true;
  uint32_t generation = EEPROM.readUInt(EE_UINT_PRESET_NAMES_MAGIC) == NAME_MAGIC ?
                        EEPROM.readUInt(EE_UINT_PRESET_NAMES_VERSION) + 1 : 0;
  if (namesChanged && !stageNames(first, last, name, generation)) {
    free(before);
    Serial.println("[presets] Name file write/verification failed; saved presets unchanged");
    return false;
  }
  for (int i = first; i <= last; ++i) writePreset(i, value);
  if (namesChanged) {
    EEPROM.writeUInt(EE_UINT_PRESET_NAMES_MAGIC, NAME_MAGIC);
    EEPROM.writeUInt(EE_UINT_PRESET_NAMES_VERSION, generation);
  }
  bool ok = CommitSettings("preset", true);
  if (!ok) {
    // Do not leave a failed edit in the EEPROM RAM buffer for a later unrelated commit.
    for (size_t i = 0; i < EE_TOTAL_CNT; ++i) EEPROM.writeByte(i, before[i]);
  } else {
    for (int i = first; i <= last; ++i) {
      presets[i] = value;
      memset(names[i], 0, sizeof(names[i]));
      memcpy(names[i], name, strlen(name));
    }
  }
  free(before);
  return ok;
}

bool SavePreset(uint8_t slot, const mem& preset, const char* name) {
  mem value = preset;
  value.RDSPI[sizeof(value.RDSPI) - 1] = '\0';
  value.RDSPS[sizeof(value.RDSPS) - 1] = '\0';
  // The caller may pass PresetName(slot); avoid overwriting that buffer before copying it.
  char copy[PRESET_NAME_BYTES + 1] = {};
  if (!name || !ValidPresetName(name, strnlen(name, sizeof(copy)))) return false;
  memcpy(copy, name, strlen(name));
  return update(slot, slot, value, copy);
}

bool DeletePresets(uint8_t first, uint8_t last) {
  mem empty{};
  empty.band = BAND_FM;
  empty.ms = true;
  empty.demod = 255;
  return update(first, last, empty, "");
}
