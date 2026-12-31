#pragma once
#include <stdint.h>
#include <string.h>

// Never publish bytes from a previous cycle or across a missing segment.
struct EnhancedText {
  char data[129] = {};
  uint8_t next = 0;
  bool pending = false;
  void reset() { next = 0; pending = false; }
  // Returns byte count, including zero for an explicit empty message, or -1.
  int push(unsigned index, uint16_t c, uint16_t d, bool utf8) {
    char part[4] = {char(c>>8),char(c),char(d>>8),char(d)};
    if (index >= 32) { reset(); return -1; }
    unsigned at = index*4;
    if (index && next == index+1 && !memcmp(data+at,part,4)) return -1;
    if (!index) {
      // A transmitter may repeat a short text without a terminator.
      int previous = pending && next>1 ? next*4 : -1;
      if (previous>0) memcpy(saved,data,previous+1);
      reset();
      memset(data,0,sizeof data);
      memcpy(data,part,4);
      next=1;
      int n=finish(0,utf8);
      if (n<0 && previous>0) { useSaved=true; return previous; }
      return n;
    }
    if (!pending || index!=next) { reset(); return -1; }
    memcpy(data+at,part,4);
    ++next;
    return finish(at,utf8);
  }
  const char* text() const { return useSaved ? saved : data; }
private:
  bool useSaved=false;
  char saved[129] = {};
  int finish(unsigned at,bool utf8) {
    useSaved=false;
    for(unsigned i=at;i<at+4;i+=utf8?1:2) {
      unsigned ch=uint8_t(data[i]);
      if(!utf8) ch=ch*256+uint8_t(data[i+1]);
      if(ch==0 || ch==13 || ch==10) { data[i]=0; reset(); return i; }
    }
    if(next==32){ reset(); return 128; }
    pending=true;
    return -1;
  }
};
