#ifndef WEBREMOTE_H
#define WEBREMOTE_H

// Built-in web remote: serves a mobile-friendly control page on the tuner itself,
// so a phone on the same Wi-Fi / hotspot needs no PC relay and no login.
void handleRemote();
void handleRemoteStatus();
void handleRemotePresets();
void handleRemotePresetSave();
void handleRemotePresetOptions();
void handleStationCatalog();
void handleStationRegion();
void handleRemoteCmd();
void handleRemoteMemoryPage();
void handleRemoteConfigPage();
void handleRemoteMcpPage();
void handleRemoteSkill();
void handleRemoteScreenshot();

#endif
