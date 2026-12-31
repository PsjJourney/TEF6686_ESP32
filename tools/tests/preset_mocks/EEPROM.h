#pragma once
#include <array>
#include <cstdint>
#include <cstring>
struct EEPROMMock {
  std::array<uint8_t, 2719> ram{}, disk{};
  uint8_t readByte(size_t pos) { return ram.at(pos); }
  void writeByte(size_t pos, uint8_t v) { ram.at(pos) = v; }
  uint32_t readUInt(size_t pos) { uint32_t v; std::memcpy(&v, ram.data() + pos, 4); return v; }
  void writeUInt(size_t pos, uint32_t v) { std::memcpy(ram.data() + pos, &v, 4); }
};
extern EEPROMMock EEPROM;
