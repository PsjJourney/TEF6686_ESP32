#ifndef ROOM_H
#define ROOM_H

#include <stddef.h>
#include <stdint.h>

void MemoryBegin();                                                 // Before anything else in setup()
bool MakeRoom(size_t bytes);                                        // Before a large piece of work: the sound over Wi-Fi holds back until this much is free
extern volatile uint32_t memoryShort;                               // millis() when somebody had to wait for memory
void ShowConnections();
void FreeGone();                                                    // Once a second: gives back what dead connections hold
extern volatile uint32_t memoryWaits, memoryFailed, memoryGone;
extern volatile bool memoryHeld;

#endif
