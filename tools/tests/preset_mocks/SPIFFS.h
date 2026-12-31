#pragma once
#include <algorithm>
#include <cstring>
#include <map>
#include <string>
#include <vector>
extern int writeBudget;
extern bool failOpen, corruptRead;
namespace fs {
struct File {
  std::vector<uint8_t>* data = nullptr;
  size_t position = 0;
  explicit operator bool() const { return data != nullptr; }
  size_t size() const { return data ? data->size() : 0; }
  size_t read(uint8_t* out, size_t count) {
    if (!data) return 0;
    count = std::min(count, data->size() - position);
    std::memcpy(out, data->data() + position, count);
    if (corruptRead && count) out[0] ^= 1;
    position += count;
    return count;
  }
  size_t write(const uint8_t* in, size_t count) {
    if (writeBudget >= 0) { count = std::min(count, size_t(writeBudget)); writeBudget -= count; }
    data->insert(data->end(), in, in + count);
    return count;
  }
  void flush() {}
  void close() { data = nullptr; }
};
}
struct SPIFFSMock {
  std::map<std::string, std::vector<uint8_t>> files;
  fs::File open(const char* path, const char* mode) {
    if (failOpen || (*mode == 'r' && !files.count(path))) return {};
    if (*mode == 'w') files[path].clear();
    fs::File file; file.data = &files[path]; return file;
  }
};
extern SPIFFSMock SPIFFS;
