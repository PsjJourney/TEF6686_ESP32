#include "station_lookup.h"
#include "station_catalog_index.h"
#include <cstring>

StationLabel ChooseStationLabel(const char* preset, const char* ps, bool longPS, StationMatch match) {
  if (preset && *preset) return {preset, "LOC"};
  if (longPS) return {"", "PS:"};
  for (const unsigned char* p = reinterpret_cast<const unsigned char*>(ps); p && *p; ++p)
    if (*p > ' ') return {"", "PS:"};
  return {*match.name ? match.name : "", *match.name ? "CAT" : "PS:"};
}

int StationRegionIndex(const char* key) {
  if (!key) return -1;
  for (unsigned i = 0; i < sizeof(catalogRegions) / sizeof(*catalogRegions); ++i)
    if (!strcmp(key, catalogRegions[i].key)) return i;
  return -1;
}

const char* StationRegionKey(int index) {
  return index >= 0 && unsigned(index) < sizeof(catalogRegions) / sizeof(*catalogRegions) ? catalogRegions[index].key : "";
}

StationMatch FindCatalogStation(int region, uint32_t hz) {
  if (region < 0 || unsigned(region) >= sizeof(catalogRegions) / sizeof(*catalogRegions)) return {"", false};
  // Keep the full UTF-8 list in one bounded buffer, rebuilt only on tuning/region changes.
  // The generator sizes it for the longest same-frequency list in the entire catalog.
  static char label[catalogLabelBytes]{};
  static int cachedRegion = -1;
  static uint32_t cachedHz = 0;
  static bool ambiguous = false;
  if (cachedRegion == region && cachedHz == hz) return {label, ambiguous};
  cachedRegion = region;
  cachedHz = hz;
  bool selected[sizeof(catalogNames) / sizeof(*catalogNames)]{};
  unsigned lo = 0, hi = sizeof(catalogEntries) / sizeof(*catalogEntries);
  while (lo < hi) {
    const unsigned mid = lo + (hi - lo) / 2;
    if (catalogEntries[mid].hz < hz) lo = mid + 1; else hi = mid;
  }
  for (unsigned i = lo; i < sizeof(catalogEntries) / sizeof(*catalogEntries) && catalogEntries[i].hz == hz; ++i) {
    const auto& entry = catalogEntries[i];
    if (region && entry.region != region && catalogRegions[entry.region].province != region) continue;
    selected[entry.name] = true;
  }
  unsigned count = 0, used = 0;
  for (unsigned i = 0; i < sizeof(catalogNames) / sizeof(*catalogNames); ++i) {
    if (!selected[i]) continue;
    if (count++) {
      const char separator[] = "，";
      memcpy(label + used, separator, sizeof(separator) - 1);
      used += sizeof(separator) - 1;
    }
    const unsigned size = strlen(catalogNames[i]);
    memcpy(label + used, catalogNames[i], size);
    used += size;
  }
  label[used] = '\0';
  ambiguous = count > 1;
  return {label, ambiguous};
}
