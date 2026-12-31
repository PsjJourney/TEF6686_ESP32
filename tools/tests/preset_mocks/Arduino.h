#pragma once
#include <cstdint>
#include <string>
#include <type_traits>
using byte = uint8_t;
#define PROGMEM
struct SerialMock {
  void println(const char*) {}
  template<class... T> void printf(const char*, T...) {}
};
extern SerialMock Serial;
struct String : std::string {
  using std::string::string;
  using std::string::operator=;
  String(const std::string& s) : std::string(s) {}
  template<class T, typename std::enable_if<std::is_integral<T>::value, int>::type = 0>
  String(T n) : std::string(std::to_string(n)) {}
};
