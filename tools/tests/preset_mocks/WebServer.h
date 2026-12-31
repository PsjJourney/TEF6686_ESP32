#pragma once
#include "Arduino.h"
#include <map>
#define CONTENT_LENGTH_UNKNOWN size_t(-1)
struct WebServerMock {
  std::map<std::string, String> args;
  int status = 0;
  String body;
  bool hasArg(const char* key) { return args.count(key) != 0; }
  String arg(const char* key) { return args[key]; }
  void sendHeader(const char*, const char*) {}
  void setContentLength(size_t) {}
  void send(int code, const char*, const String& text) { status = code; body = text; }
  void sendContent(const String& text) { body += text; }
};
extern WebServerMock webserver;
