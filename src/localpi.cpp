// PI logo import, USB only. One acknowledged line at a time, hex payload <= 96 bytes.
#include <Arduino.h>
#include <FS.h>
using fs::FS;
#include <SPIFFS.h>
#include "slideshow.h"

static const char *tmp="/pi_import.tmp";
static fs::File out;
static char dest[24], old[24];
static unsigned long activeAt;
static uint32_t length, expected, offset;
extern void LogoRescan();

static void abortFile() {
  if(out) out.close();
  if(SPIFFS.exists(tmp)) SPIFFS.remove(tmp);
  offset=0;
}
static void reply(const char *msg) { Serial.printf("@PI %s\n",msg); }
static void fail(const char *msg) { abortFile(); reply(msg); }
static bool matches(const char *name) {
  if(!SPIFFS.exists(name)) return false;
  fs::File f=SPIFFS.open(name,"r");
  if(!f || f.size()!=length) return false;
  uint8_t buf[128];
  uint32_t a=1,b=0;
  for(uint32_t pos=0;pos<length;) {
    size_t n=f.read(buf,min<size_t>(sizeof(buf),length-pos));
    if(!n) return false;
    for(size_t i=0;i<n;++i){ a=(a+buf[i])%65521; b=(b+a)%65521; }
    pos+=n;
  }
  return ((b<<16)|a)==expected;
}
static int nib(char c) {
  return c>='0'&&c<='9'?c-'0':c>='A'&&c<='F'?c-'A'+10:-1;
}
// Only files created by the logo importer or the RFT receiver. No arbitrary paths.
static bool logoFile(const char *p){
  if(!p) return false;
  bool local=strncmp(p,"/local_",7)==0;
  if(!local && strncmp(p,"/logo_",6)!=0) return false;
  p+=local?7:6;
  if(strlen(p)!=8) return false;
  for(int i=0;i<4;i++) if(nib(p[i])<0) return false;
  return !strcmp(p+4,".jpg") || !strcmp(p+4,local?".bak":".png");
}
static void listPI(){
  fs::File root=SPIFFS.open("/","r");
  if(!root || !root.isDirectory()){reply("FS");return;}
  unsigned count=0;
  while(true){
    fs::File file=root.openNextFile();
    if(!file) break;
    const char *entry=file.path();
    if(entry && entry[0]=='/' && entry[1]=='/') ++entry;
    if(!file.isDirectory() && logoFile(entry)){
      Serial.printf("@PI ITEM %s %u\n",entry,(unsigned)file.size());
      ++count;
    }
    file.close();
    delay(1);
  }
  root.close();
  activeAt=millis();
  Serial.printf("@PI LISTED %u %u\n",count,(unsigned)(SPIFFS.totalBytes()-SPIFFS.usedBytes()));
}

bool PiBusy(){
  if(activeAt && millis()-activeAt>20000){abortFile();activeAt=0;LogoRescan();}
  return activeAt!=0;
}
void PiCommand(const String &s) {
  if(s=="@PI HELLO") {
    if(!SPIFFS.totalBytes()){reply("FS");return;}
    abortFile();
    activeAt=millis();
    LogoRescan();
    Serial.printf("@PI READY1 %u\n",(unsigned)(SPIFFS.totalBytes()-SPIFFS.usedBytes()));
    return;
  }
  if(!PiBusy()){reply("TIMEOUT");return;}
  activeAt=millis();
  if(s=="@PI END"){abortFile();activeAt=0;LogoRescan();reply("BYE");return;}
  if(!out && s=="@PI LIST"){listPI();return;}
  if(!out && s.startsWith("@PI REMOVE ")){
    const char *path=s.c_str()+11;
    if(s.length()!=strlen(s.c_str()) || !logoFile(path)){reply("INVALID");return;}
    if(!SPIFFS.exists(path)){reply("ABSENT");return;}
    if(!SPIFFS.remove(path) || SPIFFS.exists(path)){reply("FAILED");return;}
    Serial.printf("@PI REMOVED %s\n",path);
    return;
  }
  if(s.startsWith("@PI PUT ")){
    abortFile();
    unsigned pi,n,hash;
    if(sscanf(s.c_str(),"@PI PUT %4x %u %8x",&pi,&n,&hash)!=3||!pi||n<4||n>32768){reply("INVALID");return;}
    length=n;expected=hash;
    snprintf(dest,sizeof(dest),"/local_%04X.jpg",pi);
    snprintf(old,sizeof(old),"/local_%04X.bak",pi);
    if(SPIFFS.exists(old)){
      if(!SPIFFS.exists(dest)){if(!SPIFFS.rename(old,dest)){reply("RESTORE");return;}}
      else SPIFFS.remove(old);
    }
    if(matches(dest)){reply("SAME");return;}
    if(SPIFFS.totalBytes()-SPIFFS.usedBytes()<length+49152U){reply("FULL");return;}
    out=SPIFFS.open(tmp,"w");
    reply(out?"SEND":"OPEN");
    return;
  }
  if(!out){reply("NOFILE");return;}
  if(s.startsWith("@PI D ")){
    uint8_t buf[96];
    size_t n=(s.length()-6)/2;
    if(!n||n>sizeof(buf)||s.length()!=6+2*n||offset+n>length){fail("SIZE");return;}
    for(size_t i=0;i<n;++i){
      int a=nib(s[6+2*i]),b=nib(s[7+2*i]);
      if(a<0||b<0){fail("HEX");return;}
      buf[i]=(a<<4)|b;
    }
    if(!offset && (n<2||buf[0]!=255||buf[1]!=216)){fail("JPEG");return;}
    if(out.write(buf,n)!=n){fail("WRITE");return;}
    offset+=n;Serial.printf("@PI ACK %u\n",(unsigned)offset);return;
  }
  if(s=="@PI SAVE" && offset==length){
    out.close();
    if(!matches(tmp)){fail("CHECK");return;}
    bool had=SPIFFS.exists(dest);
    if(had&&!SPIFFS.rename(dest,old)){fail("RENAME");return;}
    if(!SPIFFS.rename(tmp,dest)){
      if(had) SPIFFS.rename(old,dest);
      fail("RENAME");return;
    }
    if(had) SPIFFS.remove(old);
    Serial.printf("@PI OK %u\n",(unsigned)(SPIFFS.totalBytes()-SPIFFS.usedBytes()));
    return;
  }
  fail("INCOMPLETE");
}
