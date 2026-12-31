#pragma once
#include "Arduino.h"
#include "WebServer.h"
enum { DEMOD_AM, DEMOD_USB, DEMOD_LSB, DEMOD_NFM, DEMOD_CW, DEMOD_RTTY, DEMOD_SAM, DEMOD_WFM, DEMOD_PSK };
extern unsigned int ConverterSet, LowEdgeSet, HighEdgeSet, LowEdgeOIRTSet, HighEdgeOIRTSet;
extern unsigned int LWLowEdgeSet, LWHighEdgeSet, MWLowEdgeSet, MWHighEdgeSet, SWLowEdgeSet, SWHighEdgeSet;
extern unsigned int AIRLowEdgeSet, AIRHighEdgeSet;
bool AirBandAvailable();
