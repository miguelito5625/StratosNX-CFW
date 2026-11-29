#pragma once

#include "core/types.hpp"

namespace Storage {
    constexpr const char* SAVE_DIR      = "sdmc:/switch/elena_mundo_peluche";
    constexpr const char* SAVE_PATH     = "sdmc:/switch/elena_mundo_peluche/save.dat";
    constexpr const char* SETTINGS_PATH = "sdmc:/switch/elena_mundo_peluche/settings.cfg";

    void ensureSaveDir();

    bool hasSaveFile();
    bool loadSave(SaveData& out);
    bool writeSave(const SaveData& data);

    bool loadSettings(SettingsData& out);
    bool writeSettings(const SettingsData& data);
}
