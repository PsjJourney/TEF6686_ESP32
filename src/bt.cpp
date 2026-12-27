#include "bt.h"
#include "audio.h"
#include <nvs.h>

#if CONFIG_IDF_TARGET_ESP32 && CONFIG_BT_ENABLED
#include <esp_bt.h>
#include <esp_heap_caps_init.h>
#include <freertos/message_buffer.h>

// The library of Espressif for this takes 500 kB of the flash. Here is only what a source of sound needs, on top of their controller:
// HCI (find, pair, connect), L2CAP (channels), SDP (one record), AVDTP (the stream). The coder of the sound is theirs

// ---------------------------------------------------------------- Wi-Fi or Bluetooth
static RTC_NOINIT_ATTR uint32_t tries, triesMagic;                  // Starts in this mode that did not last a minute
static int8_t mode = -1;

bool BtMode() {
  if (mode >= 0) return mode;
  mode = 0;
  if (triesMagic != 0x42544254) {
    triesMagic = 0x42544254;
    tries = 0;
  }
  SoundStoreLoad();
  if (soundStore.output != 3) return false;
  if (++tries > 3) return false;                                    // The radio must work whatever happens. AudioLoad() turns the setting off
  mode = 1;
  return true;
}

extern "C" bool btInUse() {                                         // Asked by the core before setup()
  return BtMode();
}

extern "C" uint32_t _bt_iram_start, _bt_iram_end, _bt_bss_start, _bt_bss_end;   // See tools/protect.py

void BtBoot() {
  if (BtMode()) {
    esp_bt_controller_mem_release(ESP_BT_MODE_BLE);
    return;
  }
  const uint32_t code[8] = {MALLOC_CAP_EXEC | MALLOC_CAP_32BIT | MALLOC_CAP_INTERNAL};
  if (&_bt_iram_end - &_bt_iram_start > 64) heap_caps_add_region_with_caps(code, (intptr_t)&_bt_iram_start, (intptr_t)&_bt_iram_end);
  if (&_bt_bss_end - &_bt_bss_start > 64) heap_caps_add_region((intptr_t)&_bt_bss_start, (intptr_t)&_bt_bss_end);
}

// ---------------------------------------------------------------- HCI
struct Coder {                                                      // SBC_ENC_PARAMS of the coder in libbt
  int16_t rate, channels, bands, count, blocks, method, pool;
  uint16_t bitrate;
  uint8_t kind, frames;
  int16_t join[8], need, factor[16], *next, pcm[256], scratch[16];
  int32_t sub[256];
  int16_t bits[16];
  uint8_t *packet, *nextPacket;
  uint16_t header, length;
};
extern "C" void SBC_Encoder(Coder *);
extern "C" void SBC_Encoder_Init(Coder *);

struct Channel {
  uint16_t psm, peer, mtu;                                          // Our end is 0x40 + place
  bool used, ours, theirs, open, mine;                              // Settings agreed by both sides; mine: we asked for it
};

enum Link : uint8_t { STARTING, IDLE, PAGING, SECURING, LINKED };
enum Phase : uint8_t { NONE, DISCOVER, CAPABILITIES, CONFIGURE, OPENING, MEDIA, READY, START, PLAYING };

extern bool speakerTest;
static const uint8_t ROOM = 6, HEAD = 9 + 12 + 1, POOL = 51, FRAMES = 5;   // 5 frames of 115 bytes fill a packet of the air
struct Work {                                                       // Only there in this mode
  uint8_t in[700], whole[700], out[HEAD + FRAMES * 115 + 8];
  Coder coder;
  Channel channel[ROOM];
  uint8_t *commands[8];
};
static Work *w = nullptr;
static MessageBufferHandle_t inbox = nullptr;
static TaskHandle_t task = nullptr;
static volatile int32_t space = 0;                                  // Packets that the controller still takes
static volatile bool forget = false, stopping = false, dry = false, listing = false, seeking = false;
static volatile uint8_t found = 0, chosen = 0;                       // Of the list, chosen from 1 on
static bool secured = false, controlAsked = false;
static volatile bool able = false, linked = false, push = false;    // It has a volume that we can set, it took ours, there is a new one for it
static volatile uint8_t level = 40;                                 // 0 to 127. Ours counts from the start on: never as loud as it happens to be
static volatile uint32_t levelAt = 0;                               // Changed, not kept yet
static uint32_t chosenAt = 0;
static int32_t loudest = 0;
static int32_t spaceAll = 0;
static uint8_t commandCount = 0, credits = 1;
static Link state = STARTING;
static Phase stream = NONE;
static uint32_t stateAt = 0, streamAt = 0;
static uint16_t handle = 0xFFFF, wholeHave = 0;
static uint8_t address[6], key[16], peer[6], name[32], peerName[32];   // Kept, and the one that is being tried
static bool known = false, haveKey = false, verbose = false;
static struct { uint8_t address[6]; int8_t rssi; uint8_t name[32]; bool asked; } list[8];
static uint8_t signalId = 0, label = 0, sink = 0, sinks[8], sinkCount = 0, pool = POOL, coded = 0;
static uint16_t sequence = 0;
static uint32_t stamp = 0, sentPackets = 0, dropped = 0;
static uint8_t lastError = 0, lastStep = 0;

#define SAY(...) do { if (verbose) Serial.printf("~b " __VA_ARGS__); } while (0)

static void Give(uint8_t *data, uint16_t n) {
  for (uint8_t i = 0; i < 100 && !esp_vhci_host_check_send_available(); i++) vTaskDelay(1);
  esp_vhci_host_send_packet(data, n);
}

static void NextCommand() {
  if (!commandCount || !credits) return;
  credits--;
  uint8_t *c = w->commands[0];
  memmove(w->commands, w->commands + 1, --commandCount * sizeof(c));
  Give(c, 4 + c[3]);
  free(c);
}

static void Command(uint16_t code, const void *data = nullptr, uint8_t n = 0, uint8_t length = 0) {
  if (length < n) length = n;
  uint8_t *c = commandCount < 8 ? (uint8_t *)calloc(1, 4 + length) : nullptr;
  if (!c) return;
  c[0] = 1;
  c[1] = code;
  c[2] = code >> 8;
  c[3] = length;
  if (n) memcpy(c + 4, data, n);
  w->commands[commandCount++] = c;
  NextCommand();
}

static void To(uint16_t code, const uint8_t *who, std::initializer_list<uint8_t> more = {}) {   // The commands that begin with an address
  uint8_t d[32];
  memcpy(d, who, 6);
  uint8_t n = 6;
  for (uint8_t b : more) d[n++] = b;
  Command(code, d, n);
}

static void Be(Link s) {
  SAY("link %u\n", s);
  state = s;
  stateAt = millis();
}

static void Be(Phase s) {
  SAY("stream %u\n", s);
  stream = s;
  streamAt = millis();
  audioBtActive = s == PLAYING;
}

static void Drop() {
  if (handle != 0xFFFF) {
    const uint8_t d[] = {(uint8_t)handle, (uint8_t)(handle >> 8), 0x13};
    Command(0x0406, d, 3);
  } else if (state == PAGING) {
    To(0x0408, peer);
  }
}

static void Connect() {                                             // Only ever to the one that was chosen in the menu
  memcpy(peer, address, 6);
  memcpy(peerName, name, sizeof(peerName));
  To(0x0405, peer, {0x18, 0xCC, 1, 0, 0, 0, 1});
  Be(PAGING);
}

static bool MayPair(const uint8_t *who) {                           // The one that was chosen, for a minute, and only when there is no key: another could use its address
  return known && !haveKey && millis() - chosenAt < 60000 && !memcmp(who, address, 6);
}

static void LoseKey() {                                             // Time again to put it in pairing mode
  if (haveKey) chosenAt = millis();
  haveKey = false;
}

static void Save() {
  soundStore.known = known;
  soundStore.haveKey = haveKey;
  memcpy(soundStore.address, address, 6);
  memcpy(soundStore.key, key, 16);
  memcpy(soundStore.name, name, sizeof(name));
  SoundStoreSave();
}

// ---------------------------------------------------------------- L2CAP
static void Send(uint16_t cid, const uint8_t *data, uint16_t n) {   // Never longer than what the controller takes
  uint8_t p[9 + 160];
  if (n > 160 || handle == 0xFFFF) return;
  p[0] = 2;
  p[1] = handle;
  p[2] = handle >> 8 | 0x20;
  p[3] = n + 4;
  p[4] = (n + 4) >> 8;
  p[5] = n;
  p[6] = n >> 8;
  p[7] = cid;
  p[8] = cid >> 8;
  memcpy(p + 9, data, n);
  __atomic_sub_fetch(&space, 1, __ATOMIC_SEQ_CST);
  Give(p, n + 9);
}

static void Signal(uint8_t code, uint8_t id, const void *data, uint8_t n) {
  uint8_t p[64] = {code, id, n, 0};
  if (n > 60) return;
  memcpy(p + 4, data, n);
  Send(1, p, n + 4);
}

static uint8_t NewId() {
  if (!++signalId) signalId = 1;
  return signalId;
}

static Channel *Find(uint16_t psm) {
  for (uint8_t i = 0; i < ROOM; i++) if (w->channel[i].used && w->channel[i].psm == psm) return &w->channel[i];
  return nullptr;
}
static uint16_t Cid(const Channel *c) {
  return 0x40 + (c - w->channel);
}
static Channel *At(uint16_t cid) {
  return cid >= 0x40 && cid < 0x40 + ROOM && w->channel[cid - 0x40].used ? &w->channel[cid - 0x40] : nullptr;
}

static const uint16_t CONTROL = 0x17, STREAMING = 0x19, SOUND = 0x8019;             // Both have the same number on the air, the second one is for the sound itself

static Channel *NewChannel(uint16_t psm, uint16_t to, bool mine) {
  for (uint8_t i = 0; i < ROOM; i++) if (!w->channel[i].used) {
    w->channel[i] = {psm, to, 672, true, false, false, false, mine};
    return &w->channel[i];
  }
  return nullptr;
}

static void Settings(Channel *c, bool plain = false) {
  const uint8_t d[] = {(uint8_t)c->peer, (uint8_t)(c->peer >> 8), 0, 0, 1, 2, 672 & 255, 672 >> 8};
  Signal(4, NewId(), d, plain ? 4 : 8);
}

static void OpenChannel(uint16_t psm) {
  Channel *c = NewChannel(psm, 0, true);
  if (!c) return;
  const uint16_t cid = Cid(c);
  const uint8_t d[] = {(uint8_t)psm, 0, (uint8_t)cid, (uint8_t)(cid >> 8)};
  Signal(2, NewId(), d, 4);
}

// ---------------------------------------------------------------- AVDTP
static const uint8_t SBC_ABLE[] = {1, 0, 7, 6, 0, 0, 0x11, 0x15, 2, POOL};   // 48 kHz, joint stereo, 16 blocks, 8 bands, loudness

static void Ask(uint8_t what, const uint8_t *data, uint8_t n) {
  Channel *c = Find(STREAMING);
  if (!c || !c->open) return;
  uint8_t d[24] = {(uint8_t)((label = (label + 1) & 15) << 4), what};
  memcpy(d + 2, data, n);
  Send(c->peer, d, n + 2);
}
static void AskSink(uint8_t what) {
  const uint8_t d = sink << 2;
  Ask(what, &d, 1);
}

static void Configure(uint8_t most) {
  pool = min(most, POOL);
  uint8_t d[12] = {(uint8_t)(sink << 2), 1 << 2};
  memcpy(d + 2, SBC_ABLE, 10);
  d[11] = pool;
  Be(CONFIGURE);
  Ask(3, d, 12);
}

static void NextSink() {
  if (!sinkCount) {
    SAY("no sink takes this\n");
    Drop();
    return;
  }
  sink = sinks[--sinkCount];
  Be(CAPABILITIES);
  AskSink(2);
}

// The place of the coding in a list of abilities, when it can do ours
static const uint8_t *FindSbc(const uint8_t *d, int n) {
  for (int i = 0; i + 1 < n && i + 2 + d[i + 1] <= n; i += 2 + d[i + 1])
    if (d[i] == 7 && d[i + 1] >= 6 && d[i + 2] >> 4 == 0 && d[i + 3] == 0 && (d[i + 4] & 0x11) == 0x11 && (d[i + 5] & 0x15) == 0x15) return d + i + 4;
  return nullptr;
}

static void Streaming(Channel *c, const uint8_t *d, uint16_t n) {
  if (n < 2) return;
  const uint8_t type = d[0] & 3, what = d[1] & 63;
  SAY("avdtp type %u what %u n %u\n", type, what, n);
  if (type == 0) {                                                  // It asks us
    uint8_t a[24] = {(uint8_t)(d[0] & 0xF0 | 2), what};
    uint8_t m = 2;
    switch (what) {
      case 1: a[m++] = 1 << 2 | (stream >= CONFIGURE ? 2 : 0); a[m++] = 0; break;
      case 2:
      case 12: memcpy(a + m, SBC_ABLE, 10); m += 10; break;
      case 3: {
        const uint8_t *s = n > 4 ? FindSbc(d + 4, n - 4) : nullptr;
        if (stream >= CONFIGURE || !s || s[0] != 0x11 || s[1] != 0x15) {
          a[0]++;                                                   // Refused: we did it already, or something we can not do
          a[m++] = 7;
          a[m++] = stream >= CONFIGURE ? 0x13 : 0x29;
        } else {
          sink = d[3] >> 2;
          pool = min(s[3], POOL);
          Be(OPENING);
        }
      } break;
      case 4: memcpy(a + m, SBC_ABLE, 10); m += 10; a[m - 1] = pool; break;
      case 6: Be(MEDIA); break;
      case 7: break;
      case 8:
      case 9:
      case 10:
      case 13: break;
      default: a[0]++; a[m++] = 0x19; break;
    }
    Send(c->peer, a, m);
    if (what == 7) Be(PLAYING);
    if (what == 9 && stream == PLAYING) Be(READY);
    if (what == 8 || what == 10) Be(NONE);
    return;
  }
  if ((d[0] >> 4) != label) return;
  if (type != 2) {
    SAY("refused what %u: %02X %02X\n", what, n > 2 ? d[2] : 0, n > 3 ? d[3] : 0);
    lastStep = what;
    lastError = d[n - 1];
    if (what == 2 || what == 3) NextSink(); else if (what != 7) Drop();   // 7: once more later
    if (what == 7) Be(READY);
    return;
  }
  switch (what) {
    case 1:
      if (stream != DISCOVER) break;
      sinkCount = 0;
      for (uint16_t i = 2; i + 1 < n && sinkCount < sizeof(sinks); i += 2)
        if (!(d[i] & 2) && d[i + 1] >> 4 == 0 && d[i + 1] & 8) sinks[sinkCount++] = d[i] >> 2;
      NextSink();
      break;
    case 2:
      if (stream != CAPABILITIES) break;
      if (const uint8_t *s = FindSbc(d + 2, n - 2)) Configure(s[3]); else NextSink();
      break;
    case 3: if (stream == CONFIGURE) { Be(OPENING); AskSink(6); } break;
    case 6: if (stream == OPENING) { Be(MEDIA); OpenChannel(SOUND); } break;
    case 7: Be(PLAYING); break;
  }
}

// ---------------------------------------------------------------- AVRCP: only the volume
static void Tell(uint8_t kind, uint8_t what, std::initializer_list<uint8_t> more) {
  Channel *c = Find(CONTROL);
  if (!c || !c->open) return;
  static uint8_t turn = 0;
  uint8_t d[24] = {(uint8_t)((turn = (turn + 1) & 15) << 4), 0x11, 0x0E, kind, 0x48, 0, 0, 0x19, 0x58, what, 0, 0, (uint8_t)more.size()}, n = 13;
  for (uint8_t b : more) d[n++] = b;
  Send(c->peer, d, n);
}
static void AskVolume() {                                           // And tell it when that changes. Those that can not do this can not set it either
  Tell(3, 0x31, {0x0D, 0, 0, 0, 0});
}

static void Remote(Channel *c, const uint8_t *d, uint16_t n) {
  if (n < 6 || d[0] & 0x0C) return;
  if (d[0] & 2) {                                                   // An answer
    if (d[5] || n < 13) return;
    SAY("volume answer %X to %02X\n", d[3] & 15, d[9]);
    const uint8_t kind = d[3] & 15;
    if (kind == 8 || kind == 10) {
      able = linked = false;
    } else if (d[9] == 0x50 && kind == 9) {                         // Only from here on it is safe to send the sound at full strength
      linked = true;
    } else if (d[9] == 0x31 && kind == 15) {
      if (!able) push = true;
      able = true;
    } else if (d[9] == 0x31 && kind == 13) {                        // Its own buttons
      if (n >= 15 && d[13] == 0x0D && linked) {
        level = d[14] & 127;
        levelAt = millis() | 1;
      }
      AskVolume();
    }
    return;
  }
  uint8_t r[16];
  uint8_t m = min<uint16_t>(n, sizeof(r));
  memcpy(r, d, m);
  r[0] |= 2;
  if (d[1] != 0x11 || d[2] != 0x0E) {
    r[0] |= 1;
    m = 3;
  } else if (d[5] == 0x7C && n >= 8) {                              // Its buttons
    r[3] = 9;
    if (d[6] == 0x41 || d[6] == 0x42) BtVolumeStep(d[6] == 0x41);   // Without a volume of its own
  } else if (d[5] == 0x30 || d[5] == 0x31) {                        // What are you
    const uint8_t panel[] = {0x0C, 0xFF, d[5], 7, 0x48, 0, 0x19, 0x58};
    memcpy(r + 3, panel, 8);
    if (d[5] == 0x31) memset(r + 8, 0xFF, 3);
    m = 11;
  } else if (d[5] == 0 && n >= 10) {
    const uint8_t no[] = {0, 0, 1, 0};
    r[3] = 10;
    memcpy(r + 10, no, 4);
    m = 14;
  } else {
    r[3] = 8;
  }
  Send(c->peer, r, m);
}

// ---------------------------------------------------------------- SDP: what we are
static const uint8_t RECORD[] = {                                   // Each: length, then the number and value of an attribute
  8, 9, 0, 0, 0x0A, 0, 1, 0, 1,
  8, 9, 0, 1, 0x35, 3, 0x19, 0x11, 0x0A,                            // Audio source
  21, 9, 0, 4, 0x35, 16, 0x35, 6, 0x19, 1, 0, 9, 0, 0x19, 0x35, 6, 0x19, 0, 0x19, 9, 1, 3,
  8, 9, 0, 5, 0x35, 3, 0x19, 0x10, 2,
  13, 9, 0, 9, 0x35, 8, 0x35, 6, 0x19, 0x11, 0x0D, 9, 1, 3,
  6, 9, 3, 0x11, 9, 0, 1, 0};

static uint8_t Attributes(uint8_t *to, const uint8_t *want, int n) {   // Those in the list of numbers and ranges
  uint8_t m = 2;
  for (const uint8_t *r = RECORD; *r; r += 1 + *r) {
    const uint16_t id = r[2] << 8 | r[3];
    for (int i = 0; i < n;) {
      const uint8_t size = want[i] == 0x0A ? 4 : 2;
      if ((want[i] != 9 && want[i] != 0x0A) || i + size >= n) break;
      const uint16_t from = want[i + 1] << 8 | want[i + 2], until = size == 4 ? want[i + 3] << 8 | want[i + 4] : from;
      i += 1 + size;
      if (id < from || id > until) continue;
      memcpy(to + m, r + 1, *r);
      m += *r;
      break;
    }
  }
  to[0] = 0x35;
  to[1] = m - 2;
  return m;
}

static void Record(Channel *c, const uint8_t *d, uint16_t n) {
  if (n < 6) return;
  uint8_t a[120] = {(uint8_t)(d[0] + 1), d[1], d[2]};
  const uint8_t *p = d + 5, *const end = d + n;
  uint8_t m = 5;
  bool ours = false;
  auto list = [&](const uint8_t *&from) -> int {                    // A list with a length of 1 or 2 bytes
    if (p + 2 > end || (*p != 0x35 && *p != 0x36)) return -1;
    const int size = *p == 0x35 ? p[1] : p + 3 <= end ? p[1] << 8 | p[2] : 0;
    from = p + (*p == 0x35 ? 2 : 3);
    if (from + size > end) return -1;
    p = from + size;
    return size;
  };
  const uint8_t *in = nullptr;
  if (d[0] == 2 || d[0] == 6) {
    const int size = list(in);
    for (int i = 0; i < size;) {
      const uint8_t len = in[i] == 0x19 ? 2 : in[i] == 0x1A ? 4 : in[i] == 0x1C ? 16 : 0;
      if (!len || i + len >= size) break;
      const uint16_t id = len == 2 ? in[i + 1] << 8 | in[i + 2] : in[i + 3] << 8 | in[i + 4];
      if (id == 0x110A || id == 0x110D || id == 0x0100 || id == 0x0019 || id == 0x1002) ours = true;
      i += 1 + len;
    }
  }
  if (d[0] == 2) {
    a[6] = a[8] = ours;
    a[5] = a[7] = 0;
    m = 9;
    if (ours) {
      const uint8_t h[] = {0, 1, 0, 1};
      memcpy(a + m, h, 4);
      m += 4;
    }
  } else if (d[0] == 4 || d[0] == 6) {
    p += d[0] == 4 ? 6 : 2;                                         // Handle and the most bytes, of which we have few
    const int size = p < end ? list(in) : -1;
    m = 7;
    if (d[0] == 4) {
      m += Attributes(a + m, in, max(size, 0));
    } else {
      const uint8_t inner = ours ? Attributes(a + m + 2, in, max(size, 0)) : 0;
      a[m] = 0x35;
      a[m + 1] = inner;
      m += 2 + inner;
    }
    a[5] = 0;
    a[6] = m - 7;
  } else {
    a[0] = 1;                                                       // Not known
    a[m++] = 0;
    a[m++] = 3;
  }
  if (a[0] != 1) a[m++] = 0;                                        // That was all
  a[3] = 0;
  a[4] = m - 5;
  Send(c->peer, a, m);
}

// ---------------------------------------------------------------- L2CAP, what comes in
static void Opened(Channel *c) {
  c->open = true;
  SAY("channel %04X open mtu %u\n", c->psm, c->mtu);
  if (c->psm == CONTROL) AskVolume();
  if (c->psm == STREAMING) {
    Be(NONE);
    if (c->mine) {
      Be(DISCOVER);
      Ask(1, nullptr, 0);
    }                                                               // Else it may want to do it itself: Look() waits for that
  } else if (c->psm == SOUND) {
    Be(READY);
    if (c->mine) {
      Be(START);
      AskSink(7);
    }
  }
}

static void Closed(Channel *c) {
  const uint16_t psm = c->psm;
  *c = {};
  if (psm == CONTROL) able = linked = false;
  if (psm == SOUND && stream > MEDIA) Be(NONE);
  if (psm == STREAMING) {
    Be(NONE);
    Drop();
  }
}

static void Signals(const uint8_t *p, uint16_t left) {
  while (left >= 4) {
    const uint8_t code = p[0], id = p[1], *d = p + 4;
    const uint16_t n = p[2] | p[3] << 8;
    if (n + 4 > left) return;
    const uint16_t a = n >= 2 ? d[0] | d[1] << 8 : 0, b = n >= 4 ? d[2] | d[3] << 8 : 0;
    SAY("signal %u a %04X b %04X c %04X\n", code, a, b, n >= 6 ? d[4] | d[5] << 8 : 0);
    switch (code) {
      case 2: {                                                     // It wants a channel: a is its use, b its end
        const uint16_t psm = a == STREAMING && Find(STREAMING) ? SOUND : a;
        const bool safe = secured || psm == 1;                       // Before the key is checked it can only ask what we are. Look() asks for the key when it does not itself
        Channel *c = safe && (psm == 1 || psm == STREAMING || (psm == CONTROL && !Find(CONTROL)) || (psm == SOUND && !Find(SOUND))) ? NewChannel(psm, b, false) : nullptr;
        const uint16_t cid = c ? Cid(c) : 0;
        const uint8_t r[] = {(uint8_t)cid, (uint8_t)(cid >> 8), (uint8_t)b, (uint8_t)(b >> 8), (uint8_t)(c ? 0 : safe ? 2 : 3), 0, 0, 0};
        Signal(3, id, r, 8);
        if (c) Settings(c);
      } break;
      case 3:                                                       // a its end, b ours
        if (Channel *c = At(b)) {
          const uint16_t result = n >= 6 ? d[4] | d[5] << 8 : 0;
          if (result == 1) break;                                   // Later
          if (result && c->psm == CONTROL) {                        // Without
            *c = {};
            break;
          }
          if (result) {
            lastStep = 100;
            lastError = result;
            *c = {};
            Drop();
            break;
          }
          c->peer = a;
          Settings(c);
        }
        break;
      case 4:
        if (Channel *c = At(a)) {
          uint8_t r[17] = {(uint8_t)c->peer, (uint8_t)(c->peer >> 8), 0, 0, 0, 0}, m = 6;
          for (uint16_t i = 4; i + 1 < n && i + 2 + d[i + 1] <= n; i += 2 + d[i + 1]) {
            const uint8_t option = d[i] & 0x7F;
            if (option == 1 && d[i + 1] == 2) c->mtu = d[i + 2] | d[i + 3] << 8;
            if (option == 4 && d[i + 1] == 9 && d[i + 2]) {         // With repeats: only the plain way here
              r[4] = 1;
              r[6] = 4;
              r[7] = 9;
              m = 17;
            }
          }
          if (b & 1) r[2] = 1;                                      // There is more to come
          Signal(5, id, r, m);
          if (!r[4] && !(b & 1)) c->theirs = true;
          if (c->ours && c->theirs && !c->open) Opened(c);
        }
        break;
      case 5:
        if (Channel *c = At(a)) {
          if (n >= 6 && (d[4] | d[5] << 8)) {
            if (!c->ours) Settings(c, true);
            break;
          }
          c->ours = true;
          if (c->theirs && !c->open) Opened(c);
        }
        break;
      case 6:
        Signal(7, id, d, 4);
        if (Channel *c = At(a)) Closed(c);
        break;
      case 7: if (Channel *c = At(b)) Closed(c); break;
      case 8: Signal(9, id, d, min<uint16_t>(n, 60)); break;
      case 10: {
        uint8_t r[12] = {d[0], d[1], (uint8_t)(a == 2 || a == 3 ? 0 : 1), 0, (uint8_t)(a == 2 ? 0x80 : a == 3 ? 2 : 0)};
        Signal(11, id, r, a == 2 ? 8 : a == 3 ? 12 : 4);
      } break;
    }
    p += n + 4;
    left -= n + 4;
  }
}

static void Data(const uint8_t *p, uint16_t n) {                    // Of the link, put together from its parts
  if (n < 4 || ((p[0] | p[1] << 8) & 0xFFF) != handle) return;
  const uint8_t part = p[1] >> 4 & 3;
  if (part != 1) wholeHave = 0; else if (!wholeHave) return;
  p += 4;
  n -= 4;
  if (wholeHave + n > sizeof(w->whole)) {
    wholeHave = 0;
    return;
  }
  memcpy(w->whole + wholeHave, p, n);
  wholeHave += n;
  if (wholeHave < 4) return;
  const uint16_t size = w->whole[0] | w->whole[1] << 8, cid = w->whole[2] | w->whole[3] << 8;
  if (wholeHave < size + 4) return;
  wholeHave = 0;
  if (cid == 1) Signals(w->whole + 4, size);
  else if (Channel *c = At(cid)) {
    if (c->psm == 1) Record(c, w->whole + 4, size);
    if (c->psm == STREAMING) Streaming(c, w->whole + 4, size);
    if (c->psm == CONTROL) Remote(c, w->whole + 4, size);
  }
}

// ---------------------------------------------------------------- HCI, what happens
static void Seen(const uint8_t *who, const uint8_t *kind, int8_t rssi, const uint8_t *text) {
  SAY("seen %02X%02X%02X%02X%02X%02X class %02X%02X%02X rssi %d\n", who[5], who[4], who[3], who[2], who[1], who[0], kind[2], kind[1], kind[0], rssi);
  if (!listing || (kind[1] & 31) != 4) return;                      // Sound only
  uint8_t i = 0;
  while (i < found && memcmp(list[i].address, who, 6)) i++;
  if (i == sizeof(list) / sizeof(list[0])) return;
  auto &one = list[i];
  if (i == found) {
    memset(&one, 0, sizeof(one));
    memcpy(one.address, who, 6);
  }
  one.rssi = rssi;
  for (uint8_t k = 0; !one.name[0] && text && k < 239 && text[k] && k + 1 + text[k] <= 240; k += 1 + text[k])
    if (text[k + 1] == 8 || text[k + 1] == 9) memcpy(one.name, text + k + 2, min<int>(text[k] - 1, sizeof(one.name) - 1));
  if (i == found) found = found + 1;
}

static void Event(const uint8_t *p, uint16_t n) {
  const uint8_t code = p[0], *d = p + 2;
  if (n < 2 || n < p[1] + 2) return;
  if (verbose && code != 0x02 && code != 0x22 && code != 0x2F && code != 0x0E && code != 0x0F) {
    Serial.printf("~b event %02X", code);
    for (uint8_t i = 0; i < p[1] && i < 12; i++) Serial.printf(code == 0x18 && i > 5 ? "" : " %02X", d[i]);   // Not the key
    Serial.print("\n");
  }
  switch (code) {
    case 0x01:
      seeking = false;
      break;
    case 0x02: Seen(d + 1, d + 10, 0, nullptr); break;
    case 0x22: Seen(d + 1, d + 9, d[14], nullptr); break;
    case 0x2F: Seen(d + 1, d + 9, d[14], d + 15); break;
    case 0x03:
      if (d[9] != 1) break;
      if (d[0]) {
        SAY("no connection: %02X\n", d[0]);
        lastStep = 101;
        lastError = d[0];
        if (state == PAGING) Be(IDLE);
        break;
      }
      handle = (d[1] | d[2] << 8) & 0xFFF;
      memset(w->channel, 0, sizeof(w->channel));
      wholeHave = 0;
      secured = able = linked = controlAsked = push = false;
      Be(NONE);
      if (state == PAGING) {
        Be(SECURING);
        Command(0x0411, d + 1, 2);
      } else {
        Be(LINKED);                                                 // It came to us and does the rest
      }
      if (!peerName[0]) To(0x0419, peer, {1, 0, 0, 0});
      break;
    case 0x04:
      if (known && !memcmp(d, address, 6) && d[9] == 1 && handle == 0xFFFF) {
        memcpy(peer, d, 6);
        To(0x0409, d, {0});                                         // As the master, which gives the sound its time
      } else {
        To(0x040A, d, {0x0F});
      }
      break;
    case 0x05:
      if (((d[1] | d[2] << 8) & 0xFFF) != handle) break;
      SAY("gone: %02X\n", d[3]);
      if (d[3] != 0x16) lastError = d[3];
      if (state == SECURING && (d[3] == 5 || d[3] == 6)) LoseKey();   // Does not know us any more, and did not even say so
      handle = 0xFFFF;
      able = linked = false;
      space = spaceAll;
      Be(NONE);
      Be(IDLE);
      break;
    case 0x06:
      if (state != SECURING) break;
      if (d[0]) {
        SAY("not paired: %02X\n", d[0]);
        lastStep = 102;
        lastError = d[0];
        if (d[0] == 5 || d[0] == 6) LoseKey();                // It does not know us any more: pair again the next time
        Drop();
      } else {
        const uint8_t on[] = {d[1], d[2], 1};
        Command(0x0413, on, 3);
      }
      break;
    case 0x07:
      for (uint8_t i = 0; !d[0] && i < found; i++) if (!memcmp(d + 1, list[i].address, 6) && !list[i].name[0]) memcpy(list[i].name, d + 7, sizeof(list[i].name) - 1);
      if (!d[0] && !peerName[0] && !memcmp(d + 1, peer, 6)) {
      memcpy(peerName, d + 7, sizeof(peerName) - 1);
      if (known && !memcmp(peer, address, 6) && memcmp(name, peerName, sizeof(name))) {
        memcpy(name, peerName, sizeof(name));
        Save();
      }
    } break;
    case 0x08:
      SAY("secured: %02X %u\n", d[0], d[3]);
      secured = !d[0] && d[3];
      if (d[0]) Drop();
      else if (state == SECURING) {
        Be(LINKED);
        if (!Find(STREAMING)) OpenChannel(STREAMING);
      }
      break;
    case 0x0E:
      credits = d[0];
      if ((d[1] | d[2] << 8) == 0x1005 && !d[3]) space = spaceAll = d[7] | d[8] << 8;
      if ((d[1] | d[2] << 8) == 0x0C1A && state == STARTING) Be(IDLE);   // The last one of the start
      if (d[3]) SAY("command %02X%02X: %02X\n", d[2], d[1], d[3]);
      NextCommand();
      break;
    case 0x0F:
      credits = d[1];
      if (d[0]) SAY("command %02X%02X: %02X\n", d[3], d[2], d[0]);
      if (d[0] && (d[2] | d[3] << 8) == 0x0405 && state == PAGING) Be(IDLE);
      NextCommand();
      break;
    case 0x16:
      if (!MayPair(d)) To(0x040E, d);
      else To(0x040D, d, {4, '0', '0', '0', '0', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}); break;   // Old ones
    case 0x17: {
      uint8_t r[22];
      const bool have = haveKey && !memcmp(d, address, 6);
      memcpy(r, d, 6);
      memcpy(r + 6, key, 16);
      Command(have ? 0x040B : 0x040C, r, have ? 22 : 6);
    } break;
    case 0x18:
      if (!known || haveKey || memcmp(d, address, 6)) break;         // Began in its minute, or there would be no key
      memcpy(key, d + 6, 16);
      haveKey = true;
      Save();
      break;
    case 0x31:                                                      // No keys, no display. And nobody but the one that was chosen
      if (MayPair(d)) To(0x042B, d, {3, 0, 4}); else To(0x0434, d, {0x18});
      break;
    case 0x33: To(MayPair(d) ? 0x042C : 0x042D, d); break;
  }
}

static int Came(uint8_t *data, uint16_t n) {                        // From the task of the controller
  if (data[0] == 4 && data[1] == 0x13) {                            // Must not get lost
    for (uint8_t i = 0; i < data[3]; i++) __atomic_add_fetch(&space, data[6 + 4 * i] | data[7 + 4 * i] << 8, __ATOMIC_SEQ_CST);
  } else if (n <= sizeof(w->in) && !xMessageBufferSend(inbox, data, n, 0)) {
    dropped++;
  }
  return 0;
}
static void Room() {}

// ---------------------------------------------------------------- The sound
static void PrepareCoder() {
  Coder &c = w->coder;
  memset(&c, 0, sizeof(c));
  c.rate = 3;
  c.channels = 3;
  c.bands = 8;
  c.blocks = 16;
  c.bitrate = 328;
  SBC_Encoder_Init(&c);
  c.pool = pool;
}

// Softer when it has no volume of its own that we can set. In 2.7 ms from the one to the other: no clicks
static void Soften(int16_t *pcm) {
  static int32_t now = 0;
  const int32_t to = linked && level ? 32768 : level * level * 32768 / (127 * 127), from = now;
  for (uint16_t i = 0; i < 256; i++) {
    loudest = max<int32_t>(loudest, abs(pcm[i]));
    now = from + (to - from) * (i / 2 + 1) / 128;
    pcm[i] = pcm[i] * now >> 15;
  }
}

static void Play() {
  static uint32_t playing = 0;
  Channel *c = Find(SOUND);
  if (!c) return;
  if (playing != streamAt) {
    playing = streamAt;
    PrepareCoder();
    coded = 0;
  }
  const uint8_t size = 13 + 2 * pool, frames = constrain((c->mtu - 13) / size, 1, FRAMES);
  while (space > 2) {                                               // The others are for the talk
    while (coded < frames) {
      if (!AudioPull(w->coder.pcm)) return;
      Soften(w->coder.pcm);
      w->coder.packet = w->out + HEAD + coded * size;
      SBC_Encoder(&w->coder);
      coded++;
    }
    const uint16_t n = 13 + coded * size;
    const uint8_t head[HEAD] = {2, (uint8_t)handle, (uint8_t)(handle >> 8 | 0x20), (uint8_t)(n + 4), (uint8_t)((n + 4) >> 8), (uint8_t)n, (uint8_t)(n >> 8), (uint8_t)c->peer, (uint8_t)(c->peer >> 8),
                                0x80, 0x60, (uint8_t)(sequence >> 8), (uint8_t)sequence, (uint8_t)(stamp >> 24), (uint8_t)(stamp >> 16), (uint8_t)(stamp >> 8), (uint8_t)stamp, 0, 0, 0, 1, coded};
    memcpy(w->out, head, HEAD);
    sequence++;
    stamp += 128 * coded;
    coded = 0;
    __atomic_sub_fetch(&space, 1, __ATOMIC_SEQ_CST);
    Give(w->out, HEAD - 13 + n);
    sentPackets++;
  }
}

// What takes too long, and what comes after a while
static void Look() {
  const uint32_t since = millis() - stateAt, streamSince = millis() - streamAt;
  if (forget) {
    forget = false;
    known = haveKey = false;
    memset(name, 0, sizeof(name));
    Drop();
    memset(address, 0, sizeof(address));
    memset(key, 0, sizeof(key));
    Save();
  }
  if (chosen) {
    const auto &one = list[chosen - 1];
    chosenAt = millis();
    if (memcmp(address, one.address, 6)) haveKey = false;           // The same one again: with the key it has, and LoseKey() when it forgot us
    memcpy(address, one.address, 6);
    memcpy(name, one.name, sizeof(name));
    known = true;
    chosen = 0;
    Save();
    Drop();
    if (state != IDLE) stateAt = millis();
  }
  static uint32_t toldAt = 0;
  if (stream >= READY && !controlAsked && streamSince > 300) {      // Many open it themselves
    controlAsked = true;
    if (!Find(CONTROL)) OpenChannel(CONTROL);
  }
  if (push && able && millis() - toldAt > 60) {
    push = false;
    toldAt = millis();
    Tell(0, 0x50, {level});
  }
  if (levelAt && (int32_t)(millis() - levelAt) > 5000) {
    levelAt = 0;
    soundStore.level = level;
    SoundStoreSave();
  }
  // Around, for the list. Not while a connection is being made
  static uint32_t soughtAt = 0;
  if (seeking && !listing) {
    seeking = false;
    Command(0x0402);
  } else if (seeking && millis() - soughtAt > 12000) {
    seeking = false;
  } else if (listing && !seeking && (state == IDLE || state == LINKED) && millis() - soughtAt > 6000) {
    uint8_t i = 0;                                                  // First the names that did not come with it
    while (i < found && (list[i].name[0] || list[i].asked)) i++;
    if (i < found) {
      list[i].asked = true;
      soughtAt = millis() - 3000;
      To(0x0419, list[i].address, {1, 0, 0, 0});
    } else {
      const uint8_t d[] = {0x33, 0x8B, 0x9E, 4, 0};                 // 5 s
      Command(0x0401, d, 5);
      seeking = true;
      soughtAt = millis();
    }
  }
  switch (state) {
    case IDLE: if (handle == 0xFFFF && known && !listing && since > 2500 && (haveKey || millis() - chosenAt < 60000)) Connect(); break;   // Not paired: a minute, then choose it again
    case PAGING:
    case SECURING:
      if (since < 25000) break;
      Drop();
      if (handle == 0xFFFF) Be(IDLE); else stateAt = millis();
      break;
    case LINKED:
      if (!Find(STREAMING) && since > 1500) {                       // It came to us but says nothing
        if (secured) {
          OpenChannel(STREAMING);
          stateAt = millis();
        } else {
          const uint8_t d[] = {(uint8_t)handle, (uint8_t)(handle >> 8)};
          Be(SECURING);
          Command(0x0411, d, 2);
        }
      }
      if (stream == NONE && since > 15000) {
        lastStep = 103;
        Drop();
        stateAt = millis();
      }
      if (Channel *c = Find(STREAMING); c && c->open) {
        if (stream == NONE && streamSince > 1500) {
          Be(DISCOVER);
          Ask(1, nullptr, 0);
        } else if (stream == READY && streamSince > 3000) {         // It paused, or did not start
          Be(START);
          AskSink(7);
        } else if (stream != NONE && stream < PLAYING && stream != READY && streamSince > 8000) {
          SAY("no answer in %u\n", stream);
          lastStep = 110 + stream;
          Drop();
          streamAt = millis();
        }
      }
      break;
    default: break;
  }
}

static void Task(void *) {
  static const esp_vhci_host_callback_t back = {Room, Came};
  esp_vhci_host_register_callback(&back);
  static const uint8_t mask[] = {0xFF, 0xFF, 0xFB, 0xFF, 0x07, 0xF8, 0xBF, 0x3D}, kind[] = {0x0C, 0x01, 0x28}, timeout[] = {0, 0x20}, policy[] = {5, 0}, one = 1, two = 2;
  Command(0x0C03);
  Command(0x1005);
  Command(0x0C01, mask, 8);
  Command(0x0C13, "TEF6686", 7, 248);
  Command(0x0C24, kind, 3);
  Command(0x0C18, timeout, 2);
  Command(0x0C45, &two, 1);
  Command(0x0C56, &one, 1);
  uint32_t began = millis();
  bool last = false;
  while (!stopping) {
    const size_t n = xMessageBufferReceive(inbox, w->in, sizeof(w->in), pdMS_TO_TICKS(audioBtActive ? 4 : 20));
    if (n > 1 && w->in[0] == 4) Event(w->in + 1, n - 1);
    if (n > 1 && w->in[0] == 2) Data(w->in + 1, n - 1);
    if (!last && commandCount < 6) {                                // Did not fit with the others
      last = true;
      Command(0x080F, policy, 2);
      Command(0x0C1A, &two, 1);
    }
    Look();
    if (stream == PLAYING) Play();
    if (dry && stream != PLAYING) {                                 // Test: all but the sending
      if (!audioBtActive) PrepareCoder();
      audioBtActive = true;
      while (AudioPull(w->coder.pcm)) {
        Soften(w->coder.pcm);
        w->coder.packet = w->out + HEAD;
        SBC_Encoder(&w->coder);
        sentPackets++;
      }
    }
    if (began && millis() - began > 60000) began = tries = 0;
  }
  audioBtActive = false;
  task = nullptr;
  vTaskDelete(nullptr);
}

void BtStart() {
  if (!BtMode() || task) return;
  known = soundStore.known;
  haveKey = soundStore.haveKey;
  memcpy(address, soundStore.address, 6);
  memcpy(key, soundStore.key, 16);
  memcpy(name, soundStore.name, sizeof(name));
  if (soundStore.level != 255) level = soundStore.level;
  chosenAt = millis();
  esp_bt_controller_config_t c = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
  c.mode = ESP_BT_MODE_CLASSIC_BT;
  c.bt_max_acl_conn = 2;                                            // With 1 it refuses to call anyone (error 09)
  c.bt_max_sync_conn = 0;
  esp_err_t e = esp_bt_controller_init(&c);
  if (e == ESP_OK) e = esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT);
  w = e == ESP_OK ? (Work *)calloc(1, sizeof(Work)) : nullptr;
  inbox = w ? xMessageBufferCreate(2048) : nullptr;
  stopping = false;
  if (!inbox || xTaskCreatePinnedToCore(Task, "bt", 4096, nullptr, 4, &task, 0) != pdPASS) {
    task = nullptr;
    lastStep = 120;
    lastError = e;
  }
}

void BtStop() {
  if (!BtMode() || !task) return;
  stopping = true;
  for (uint8_t i = 0; i < 100 && task; i++) delay(5);
  esp_bt_controller_disable();
  esp_bt_controller_deinit();
}

extern const char *textUI(uint16_t number);
static uint8_t place = 0;                                           // In the list, 0 leaves all as it is

void BtList(bool on) {
  if (on == listing || !w) return;
  if (on) found = place = 0;
  listing = on;
}

bool BtListChanged() {
  static uint32_t last = 0;
  static uint8_t shown = 0;
  uint32_t now = found;
  for (uint8_t i = 0; i < found; i++) now = now * 2 + !!list[i].name[0];
  const bool changed = now != last;
  if (changed && place && place == (uint8_t)(shown + 1)) place = 0;   // Another one came in at this place: never delete or take by mistake
  shown = found;
  last = now;
  return changed;
}

static uint8_t Last() {                                             // After the devices: delete the one that is kept
  return found + (known ? 1 : 0);
}

void BtListTurn(bool up) {
  place = (place + (up ? 1 : Last())) % (Last() + 1);
}

void BtListTake() {
  if (listing && place && place <= found) chosen = place;
  if (listing && known && place == found + 1) forget = true;
  BtList(false);
}

String BtListText() {
  if (!BtMode()) return "Audio > Bluetooth !";                      // Only then is there a transmitter
  if (!place) return String(known ? BtName() : "...") + " (" + String(found) + ")";
  if (place > found) return String(textUI(366)) + " " + String(BtName()).substring(0, 12);
  const auto &one = list[place - 1];
  char t[48];
  if (one.name[0]) snprintf(t, sizeof(t), "%u/%u %.18s", place, found, (const char *)one.name);
  else snprintf(t, sizeof(t), "%u/%u %02X:%02X:%02X", place, found, one.address[2], one.address[1], one.address[0]);
  return t;
}

bool BtConnected() {
  return stream == PLAYING;
}

int BtVolume() {
  return (level * 100 + 63) / 127;
}

void BtVolumeStep(bool up) {                                        // 16 steps, as a telephone
  level = constrain((level + 4) / 8 * 8 + (up ? 8 : -8), 0, 127);
  push = true;
  levelAt = millis() | 1;
}

const char *BtName() {                                              // Also without the task, for the menu
  return (const char *)(BtMode() ? name : soundStore.name);
}

void BtCommand(const char *command) {
  switch (command[0]) {
    case 'v': verbose = !verbose; break;
    case 'f': forget = true; break;
    case 'q': speakerTest = !speakerTest; break;                    // The speaker of the radio off: is there still sound for the other one
    case '+':
    case '-': BtVolumeStep(command[0] == '+'); break;
    case 'k': Serial.printf("~knob %u %u %u\n", analogRead(12), analogRead(15), analogRead(13)); break;   // Is the volume knob wired to anything? 35 is the squelch, 13 the battery
    case 's':                                                       // The list, as the menu does it
      BtList(!listing);
      Serial.printf("~bt list %d\n", listing);
      break;
    case 'l':
      for (uint8_t i = 0; i < found; i++) Serial.printf("~bt %u %02X%02X%02X%02X%02X%02X %d %s\n", i + 1, list[i].address[5], list[i].address[4], list[i].address[3], list[i].address[2], list[i].address[1], list[i].address[0], list[i].rssi, list[i].name);
      break;
    case 'p':
      dry = !dry;
      if (!dry && stream != PLAYING) audioBtActive = false;
      break;
    case 'c':                                                       // One of the list
      if (atoi(command + 1) > 0 && atoi(command + 1) <= found) {
        chosen = atoi(command + 1);
        BtList(false);
      }
      break;
    case '1':
    case '0': {                                                     // On or off, and start again
      soundStore.output = command[0] == '1' ? 3 : 0;
      SoundStoreSave();
      tries = 0;
      delay(50);
      ESP.restart();
    } break;
    case 't': {                                                     // The coder: a file of 200 frames, L 1000 Hz and R 3000 Hz
      if (!w || stream == PLAYING) break;
      static uint8_t f[128];
      PrepareCoder();
      for (int i = 0; i < 200; i++) {
        for (int k = 0; k < 128; k++) {
          const float t = (i * 128 + k) / 48000.0f * 6.2831853f;
          w->coder.pcm[2 * k] = 16000 * sinf(1000 * t);
          w->coder.pcm[2 * k + 1] = 8000 * sinf(3000 * t);
        }
        w->coder.packet = f;
        const uint32_t since = micros();
        SBC_Encoder(&w->coder);
        const uint32_t took = micros() - since;
        Serial.printf("~sbc %u %u ", (unsigned)took, w->coder.length);
        for (int k = 0; k < 13 + 2 * POOL; k++) {
          Serial.printf("%02X", f[k]);
          if (k % 32 == 31) Serial.flush();
        }
        Serial.print("\n");
        Serial.flush();
      }
    } break;
  }
  Serial.printf("~volume %d%% %s speaker %s loudest %d\n", BtVolume(), linked ? "of its own" : "made here", speakerOff ? "off" : "on", (int)loudest);
  loudest = 0;
  Serial.printf("~bt mode %d link %u stream %u known %d key %d name %s space %d of %d sent %u dropped %u step %u error %02X tries %u free %u min %u stack %u\n", BtMode(), state, stream, known, haveKey, name, (int)space, (int)spaceAll,
                (unsigned)sentPackets, (unsigned)dropped, lastStep, lastError, (unsigned)tries, (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT), task ? (unsigned)uxTaskGetStackHighWaterMark(task) : 0);
}

#else                                                               // Another chip: without
bool BtMode() { return false; }
void BtBoot() {}
void BtStart() {}
void BtStop() {}
bool BtConnected() { return false; }
int BtVolume() { return 0; }
void BtVolumeStep(bool) {}
const char *BtName() { return ""; }
void BtList(bool) {}
bool BtListChanged() { return false; }
void BtListTurn(bool) {}
void BtListTake() {}
String BtListText() { return "-"; }
void BtCommand(const char *) {}
#endif

String BtText() {
  return BtName()[0] ? (BtConnected() ? String("> ") : String()) + BtName() : String("-");
}
