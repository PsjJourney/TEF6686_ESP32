#pragma once

// V102 only, temporary AM patch. Use the per-frame ROM 0215 return point and
// inactive detector slot as in SuperOmega's audio_patch.h. No DAC writes.
// X[0566] and X[056e] track the two aligned 16-word IF rings on this DP-666.
// Keep 128 *16-bit* complex pairs, newest first. The destination derives
// from the masked counter, never from an address supplied over USB.
#define RFWORD(i,a,m,c) {i, {uint8_t((a)>>8), uint8_t(a), uint8_t((m)>>8), uint8_t(m), uint8_t((c)>>8), uint8_t(c)}}
#define RFHOOK(entry,start,tail) \
  RFWORD(entry,    0xF000,0x3800+start,0xD080), \
  RFWORD(start,    0xF000,0x1EE0,0x6008), \
  RFWORD(start+1,  0xF000,0x0566,0x6009), \
  RFWORD(start+2,  0xF000,0x2203,0xF000), \
  RFWORD(start+3,  0xF000,0x2204,0xF000), \
  RFWORD(start+4,  0x90C3,0x007F,0x6002), \
  RFWORD(start+5,  0xF000,0x3800+tail+5,0xD180), \
  RFWORD(start+6,  0x9F3C,0x1EF0,0x6003), \
  RFWORD(start+7,  0xC310,0x7000,0xF000), \
  RFWORD(start+8,  0x8000,0x7000,0xF000), \
  RFWORD(start+9,  0x8018,0x7000,0xF000), \
  RFWORD(start+10, 0xF000,0x3100,0xF000), \
  RFWORD(start+11, 0xF000,0x2019,0xF000), \
  RFWORD(start+12, 0xF000,0x210A,0xF000), \
  RFWORD(start+13, 0xF000,0x2010,0xF000), \
  RFWORD(start+14, 0xF000,0x056E,0x6009), \
  RFWORD(start+15, 0xF000,0x7000,0xF000), \
  RFWORD(start+16, 0xF000,0x2019,0xF000), \
  RFWORD(start+17, 0xF000,0x3800+tail,0xD080), \
  RFWORD(tail,     0xF000,0x2011,0xF000), \
  RFWORD(tail+1,   0xF000,0x1020,0xF000), \
  RFWORD(tail+2,   0xF000,0x1021,0xF000), \
  RFWORD(tail+3,   0xF000,0x310A,0xF000), \
  RFWORD(tail+4,   0xF000,0x3204,0xF000), \
  RFWORD(tail+5,   0xF000,0x7000,0xD008)
static const PatchWord liveAm102[] = { RFHOOK(36,683,647) };
static const PatchWord liveNfm102[] = { RFHOOK(33,92,110) };
#undef RFHOOK
#undef RFWORD
