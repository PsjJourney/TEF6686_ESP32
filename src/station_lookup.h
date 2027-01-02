#pragma once
#include <stdint.h>

// name contains all distinct candidates joined with commas when ambiguous is true.
struct StationMatch { const char* name; bool ambiguous; };
struct StationLabel { const char* name; const char* tag; };
StationLabel ChooseStationLabel(const char* preset, const char* ps, bool longPS, StationMatch match);
StationMatch CurrentCatalogStation();
StationLabel CurrentStationLabel();
constexpr unsigned STATION_REGION_BYTES = 128;
int StationRegionIndex(const char* key);
const char* StationRegionKey(int index);
// Returned text remains valid until a lookup with a different region/frequency.
StationMatch FindCatalogStation(int region, uint32_t hz);

bool BeginStationRegion();
bool StationRegionReady();
const char* StationRegion();
bool SaveStationRegion(const char* key);
bool ResetStationRegion();
StationMatch MatchStation(uint32_t hz);
