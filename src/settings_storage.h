#pragma once

#include <stddef.h>

// Verify the NVS read as well as EEPROM.begin(): the Arduino wrapper does not
// check the result of its final nvs_get_blob() call.
bool BeginSettings(size_t size);
bool CommitSettings(const char* reason, bool reportSuccess = false);
