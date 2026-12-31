#pragma once

// Experimental V205 p512. The hook at ROM 024B is the one used by agcPatch205.
// Arm slot 49 (X[0ED1] = 824B) only with slot 46 off and X[1EE4] cleared.
// Replay CALL 026E before using any working registers. In SSB continue at
// agcPatch205[PC=60B4], which reloads R0..R4 and R8..R10 before using them.
// On disarming in SSB restore the original slot 46. Never arm both together.
//
// X[1EDE] and X[1EDF] hold the addresses of the two ring pointer cells,
// selected on the host. Only the two sample reads use these pointers.
// The count, scratch and bounded destination follow the V102 host protocol.
// AM/NFM borrow the disabled SSB detector. SSB borrows the disabled NFM
// detector and the end of the original slot 49 routine (750..751).
// Reload the DSP program when crossing between those layouts.
#define IQ205_WORD(i,a,m,c) {i,{uint8_t((a)>>8),uint8_t(a),uint8_t((m)>>8),uint8_t(m),uint8_t((c)>>8),uint8_t(c)}}
#define IQ205_HEAD(start,tail,next) \
  IQ205_WORD(49,       0xF000,0x6000+start,0xD280), \
  IQ205_WORD(start,    0xF000,0x026E,0xD280), \
  IQ205_WORD(start+1,  0xF000,0x1EDE,0x6008), \
  IQ205_WORD(start+2,  0xF000,0x007F,0x6002), \
  IQ205_WORD(start+3,  0xF000,0x2303,0xF000), \
  IQ205_WORD(start+4,  0xF000,0x2304,0xF000), \
  IQ205_WORD(start+5,  0x90C3,0x200A,0xF000), \
  IQ205_WORD(start+6,  0xF000,0x6000+tail+5,0xD180), \
  IQ205_WORD(start+7,  0x9F3C,0x1EF0,0x6003), \
  IQ205_WORD(start+8,  0xC310,0x2089,0xF000), \
  IQ205_WORD(start+9,  0x8000,0x202A,0xF000), \
  IQ205_WORD(start+10, 0x8018,0x2019,0xF000), \
  IQ205_WORD(start+11, 0xF000,0x3200,0xF000), \
  IQ205_WORD(start+12, 0xF000,0x2020,0xF000), \
  IQ205_WORD(start+13, 0xF000,0x220A,next)
#define IQ205_STORE(tail) \
  IQ205_WORD(tail,     0xF000,0x2011,0xF000), \
  IQ205_WORD(tail+1,   0xF000,0x1020,0xF000), \
  IQ205_WORD(tail+2,   0xF000,0x1021,0xF000), \
  IQ205_WORD(tail+3,   0xF000,0x320A,0xF000), \
  IQ205_WORD(tail+4,   0xF000,0x3304,0xF000)

static const PatchWord live205[] = {
  IQ205_HEAD(708,722,0xF000),
  IQ205_STORE(722),
  IQ205_WORD(727,0xF000,0x7000,0xD008)
};

static const PatchWord liveSsb205[] = {
  // Same relative branch encoding as ssbPatch205 word 728. 826 + 1 - 81 = 746.
  IQ205_HEAD(813,746,0x8FAF),
  IQ205_STORE(746),
  IQ205_WORD(751,0xF000,0x60B4,0xD080)
};
#undef IQ205_STORE
#undef IQ205_HEAD
#undef IQ205_WORD
