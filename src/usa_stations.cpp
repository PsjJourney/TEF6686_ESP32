#include "usa_stations.h"
#include "usa_stations_table.h"

bool findUSAStation(uint16_t freq, uint16_t pi, char* callOut, char* stateOut) {
  const uint16_t states = sizeof(stationStates) / sizeof(stationStates[0]);
  for (uint16_t i = 0; i < sizeof(stationFrequencies) / sizeof(stationFrequencies[0]); i++) {
    if (stationFrequencies[i] != freq) continue;
    int lo = stationPlaces[i], hi = stationPlaces[i + 1] - 1;
    const int first = lo;
    while (lo <= hi) {
      const int mid = first + (lo - first + hi - first) / 2;                                    // The list is not everywhere in order: the same steps as ever
      if (stationPI[mid] < pi) lo = mid + 1;
      else if (stationPI[mid] > pi) hi = mid - 1;
      else {
        const uint16_t code = stationCodes[mid];
        byte state = code / 677;
        memset(callOut, 0, 7);
        if (code >= states * 677) {                                                             // One without a rule
          const StationName &other = stationOthers[code - states * 677];
          memcpy(callOut, other.call, 6);
          state = other.state;
        } else if (code % 677 == 0) {                                                           // The call follows from the PI
          const uint16_t n = pi < 21672 ? pi - 4096 : pi - 21672;
          callOut[0] = pi < 21672 ? 'K' : 'W';
          callOut[1] = 'A' + n / 676;
          callOut[2] = 'A' + n / 26 % 26;
          callOut[3] = 'A' + n % 26;
        } else {                                                                                // A translator: channel and two letters
          const uint16_t n = code % 677 - 1;
          snprintf(callOut, 7, "%c%03u%c%c", stationWest[state] ? 'K' : 'W', (freq - 8790) / 20 + 200, 'A' + n / 26, 'A' + n % 26);
        }
        memcpy(stateOut, stationStates[state], 2);
        stateOut[2] = 0;
        return true;
      }
    }
    return false;
  }
  return false;
}
