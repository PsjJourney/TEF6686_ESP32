#ifndef WEBSCAN_H
#define WEBSCAN_H

// Non-blocking spectral sweep for the built-in web remote.
// Produces the same signal levels as XDR-GTK's Sa/Sb/Sc + bare S scan,
// without stalling HTTP or the tuner's main loop.
bool WebScanActive();
void WebScanLoop();
void WebScanStop();
void handleRemoteScan();

#endif
