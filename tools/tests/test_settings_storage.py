#!/usr/bin/env python3
"""Exercise the real storage wrapper with injected EEPROM/NVS failures, without hardware."""

import pathlib
import shutil
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]


class SettingsStorageTest(unittest.TestCase):
    def test_storage_failures(self):
        compiler = shutil.which("c++")
        self.assertIsNotNone(compiler, "A host C++ compiler is required")
        with tempfile.TemporaryDirectory() as directory:
            work = pathlib.Path(directory)
            (work / "Arduino.h").write_text(r"""
#pragma once
#include <cstdint>
struct SerialMock {
  void println(const char*) {}
  template<class... T> void printf(const char*, T...) {}
};
extern SerialMock Serial;
""")
            (work / "EEPROM.h").write_text(r"""
#pragma once
#include <cstddef>
#include <cstdint>
struct EEPROMMock {
  bool beginOK = true;
  size_t size = 8;
  uint8_t bytes[8] = {0, 1, 2, 3, 4, 5, 6, 7};
  int commitCalls = 0;
  int failures = 0;
  bool begin(size_t) { return beginOK; }
  size_t length() { return size; }
  uint8_t readByte(size_t i) { return bytes[i]; }
  bool commit() { ++commitCalls; return commitCalls > failures; }
};
extern EEPROMMock EEPROM;
""")
            (work / "nvs.h").write_text(r"""
#pragma once
#include <cstddef>
using nvs_handle_t = unsigned;
using esp_err_t = int;
constexpr int ESP_OK = 0;
constexpr int NVS_READONLY = 0;
esp_err_t nvs_open(const char*, int, nvs_handle_t*);
esp_err_t nvs_get_blob(nvs_handle_t, const char*, void*, size_t*);
void nvs_close(nvs_handle_t);
const char* esp_err_to_name(esp_err_t);
struct nvs_stats_t { size_t used_entries, free_entries; };
inline esp_err_t nvs_get_stats(const char*, nvs_stats_t*) { return 1; }
""")
            (work / "esp_partition.h").write_text(r"""
#pragma once
#include <cstddef>
struct esp_partition_t { size_t size; };
constexpr int ESP_PARTITION_TYPE_DATA = 1;
constexpr int ESP_PARTITION_SUBTYPE_DATA_NVS = 2;
inline const esp_partition_t* esp_partition_find_first(int, int, const char*) { return nullptr; }
""")
            (work / "test.cpp").write_text(r"""
#include "Arduino.h"
#include "EEPROM.h"
#include "nvs.h"
#include "settings_storage.h"
#include <cassert>
#include <cstring>

SerialMock Serial;
EEPROMMock EEPROM;
int openError, readError, opens, closes;
size_t blobSize;
uint8_t blob[8];

esp_err_t nvs_open(const char* name, int mode, nvs_handle_t* handle) {
  assert(std::strcmp(name, "eeprom") == 0 && mode == NVS_READONLY);
  ++opens;
  *handle = 1;
  return openError;
}
esp_err_t nvs_get_blob(nvs_handle_t, const char* key, void* dest, size_t* size) {
  assert(std::strcmp(key, "eeprom") == 0);
  assert(*size >= blobSize);
  std::memcpy(dest, blob, blobSize);
  *size = blobSize;
  return readError;
}
void nvs_close(nvs_handle_t) { ++closes; }
const char* esp_err_to_name(esp_err_t err) { return err ? "injected error" : "ESP_OK"; }
void reset() {
  EEPROM = EEPROMMock{};
  openError = readError = opens = closes = 0;
  blobSize = sizeof blob;
  std::memcpy(blob, EEPROM.bytes, sizeof blob);
}
int main() {
  reset();
  assert(BeginSettings(8));
  assert(opens == 1 && closes == 1 && EEPROM.commitCalls == 0);

  reset(); EEPROM.beginOK = false;
  assert(!BeginSettings(8));
  assert(opens == 0 && EEPROM.commitCalls == 0);

  reset(); EEPROM.size = 7;
  assert(!BeginSettings(8));
  assert(opens == 0);

  reset(); openError = 1;
  assert(!BeginSettings(8));
  assert(closes == 0);

  reset(); readError = 1;
  assert(!BeginSettings(8));
  assert(closes == 1 && EEPROM.commitCalls == 0);

  reset(); blobSize = 7;
  assert(!BeginSettings(8));
  assert(closes == 1);

  reset(); EEPROM.bytes[1] = 0; // begin() claimed success but loaded the wrong Wi-Fi byte
  assert(!BeginSettings(8));
  assert(blob[1] == 1 && EEPROM.commitCalls == 0);

  reset();
  assert(CommitSettings("Wi-Fi on", true));
  assert(EEPROM.commitCalls == 1);

  reset(); EEPROM.failures = 1;
  assert(CommitSettings("Wi-Fi on"));
  assert(EEPROM.commitCalls == 2);

  reset(); EEPROM.failures = 10;
  assert(!CommitSettings("Wi-Fi on"));
  assert(EEPROM.commitCalls == 2);
}
""")
            executable = work / "test"
            subprocess.run([
                compiler, "-std=c++11", "-Wall", "-Wextra", "-Werror",
                "-I", str(work), "-I", str(ROOT / "src"),
                str(ROOT / "src/settings_storage.cpp"), str(work / "test.cpp"),
                "-o", str(executable),
            ], check=True)
            subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    unittest.main()
