#ifndef WEBREMOTE_H
#define WEBREMOTE_H

// Built-in web remote: serves a mobile-friendly control page on the tuner itself,
// so a phone on the same Wi-Fi / hotspot needs no PC relay and no login.
void handleRemote();
void handleRemoteStatus();
void handleRemotePresets();
void handleRemoteStations();
void handleRemoteCmd();

#endif
