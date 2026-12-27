#ifndef BT_H
#define BT_H
#include <Arduino.h>

// The sound to one Bluetooth headphone or speaker (A2DP, SBC), on the plain ESP32 only. The controller takes the memory that Wi-Fi
// needs, so it is one or the other from the start of the radio on: another choice in the menu starts the radio again
bool BtMode();                                                      // Started with Bluetooth, thus without Wi-Fi
void BtBoot();                                                      // First thing at the start: gives back the memory of what is not used
void BtStart();
void BtStop();
String BtText();                                                    // For the line of the menu
// The list in the menu: it only looks around while that is open, and nothing is connected that was not chosen there
void BtList(bool on);
bool BtListChanged();
void BtListTurn(bool up);
void BtListTake();
String BtListText();
bool BtConnected();
// The volume of what plays: its own when it lets us set that, else the sound gets softer before it goes out
int BtVolume();                                                     // In %
void BtVolumeStep(bool up);
extern bool speakerOff;                                             // Of the radio itself, while the other one plays
const char *BtName();                                               // Of the headphone, empty when there is none
void BtCommand(const char *command);                                // ~B on the USB port, for tests
#endif
