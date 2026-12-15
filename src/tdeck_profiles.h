#pragma once
#ifdef T_DECK_PLUS
#include "partition_install_layout.h"
#include <FS.h>

// Called only for explicit app changes. Normal cold boot does no snapshot I/O.
bool profileSaveActive(String &error);
bool profileSwitch(const LauncherPartitionTable &table, const LauncherPartitionEntry &app, String &error);
bool profileRestoreApp(const LauncherPartitionTable &table, const LauncherPartitionEntry &app, String &error);
bool profilePlanSd(
    fs::File &file, uint32_t offset, uint32_t size, std::vector<LauncherInstallDataPartition> &data,
    String &error
);
#endif
