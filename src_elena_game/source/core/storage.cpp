#include "core/storage.hpp"

#include <algorithm>
#include <cstdio>
#include <sys/stat.h>

namespace Storage {

void ensureSaveDir() {
    mkdir("sdmc:/switch", 0777);
    mkdir(SAVE_DIR, 0777);
}

bool hasSaveFile() {
    FILE* f = std::fopen(SAVE_PATH, "rb");
    if (!f) return false;
    SaveData tmp{};
    size_t n = std::fread(&tmp, 1, sizeof(SaveData), f);
    std::fclose(f);
    return (n == sizeof(SaveData) && tmp.magic == 0x454C4E41 && tmp.version == 1);
}

bool loadSave(SaveData& out) {
    FILE* f = std::fopen(SAVE_PATH, "rb");
    if (!f) return false;
    SaveData tmp{};
    size_t n = std::fread(&tmp, 1, sizeof(SaveData), f);
    std::fclose(f);
    if (n != sizeof(SaveData) || tmp.magic != 0x454C4E41 || tmp.version != 1) {
        return false;
    }
    out = tmp;
    return true;
}

bool writeSave(const SaveData& data) {
    ensureSaveDir();
    FILE* f = std::fopen(SAVE_PATH, "wb");
    if (!f) return false;
    size_t n = std::fwrite(&data, 1, sizeof(SaveData), f);
    std::fclose(f);
    return n == sizeof(SaveData);
}

bool loadSettings(SettingsData& out) {
    FILE* f = std::fopen(SETTINGS_PATH, "r");
    if (!f) return false;
    int m = out.musicVolume;
    int s = out.sfxVolume;
    int v = out.vibration ? 1 : 0;
    if (std::fscanf(f, "music=%d\nsfx=%d\nvibration=%d\n", &m, &s, &v) == 3) {
        out.musicVolume = std::clamp(m, 0, 100);
        out.sfxVolume   = std::clamp(s, 0, 100);
        out.vibration   = (v != 0);
        std::fclose(f);
        return true;
    }
    std::fclose(f);
    return false;
}

bool writeSettings(const SettingsData& data) {
    ensureSaveDir();
    FILE* f = std::fopen(SETTINGS_PATH, "w");
    if (!f) return false;
    std::fprintf(f, "music=%d\nsfx=%d\nvibration=%d\n",
                 data.musicVolume, data.sfxVolume, data.vibration ? 1 : 0);
    std::fclose(f);
    return true;
}

} // namespace Storage
