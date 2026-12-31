#include "comms.h"
#include "webremote.h"
#include "station_catalog_data.h"

void handleStationCatalog() {
  // Read-only firmware asset: no SPIFFS upload, partition change, or large heap copy.
  webserver.sendHeader("Content-Encoding", "gzip");
  webserver.sendHeader("Cache-Control", "no-cache");
  webserver.send_P(200, "application/json; charset=utf-8",
                   reinterpret_cast<const char*>(station_catalog_gz), sizeof(station_catalog_gz));
}
