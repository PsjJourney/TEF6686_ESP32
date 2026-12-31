#pragma once

#include <stddef.h>
#include <stdint.h>

struct Preset;
constexpr size_t PRESET_NAME_BYTES = 64;
constexpr size_t PRESET_NAME_CHARACTERS = 16;

bool ValidPresetName(const char* name, size_t length);
bool BeginPresetNames();
bool PresetStorageReady();
void ResetPresetNamesCache(); // After successfully committing factory defaults.
const char* PresetName(uint8_t slot);
// Match the tuner frequency before any converter offset; conflicting aliases are ambiguous.
const char* FindPresetName(uint8_t band, uint32_t tunerHz, int preferredSlot = -1);
uint32_t PresetRevision(uint8_t slot);
bool SavePreset(uint8_t slot, const Preset& preset, const char* name);
bool DeletePresets(uint8_t first, uint8_t last);
