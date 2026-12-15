#pragma once

#ifdef T_DECK_PLUS
#include "partition_table_model.h"

enum class SnapshotResult { Missing, Valid, Invalid };

bool tdeckSaveData(const String &key, const LauncherPartitionEntry &part);
SnapshotResult tdeckProbeData(const String &key, const char *label, uint8_t subtype, uint32_t &size);
bool tdeckRestoreData(const String &key, const LauncherPartitionEntry &part);
#endif
