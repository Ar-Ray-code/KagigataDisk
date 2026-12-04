// The tuning (kt_config_t) in the last 4 KiB sector of flash: magic, version,
// the config, CRC. A sector that is blank or not ours (e.g. what example/002
// left there) loads as the defaults.
#ifndef SETTINGS_H
#define SETTINGS_H

#include <stdbool.h>

#include "proto.h"

// Fills `cfg` from flash, or with the defaults. True if flash held a valid one.
bool settings_load(kt_config_t *cfg);

// Erases the sector and writes `cfg`. False if flash does not read back.
bool settings_save(const kt_config_t *cfg);

#endif  // SETTINGS_H
