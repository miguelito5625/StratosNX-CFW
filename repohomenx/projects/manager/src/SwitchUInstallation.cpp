#include "SwitchUInstallation.hpp"

#include <switchu/file_log.hpp>
#include <switch.h>

#include <cerrno>
#include <filesystem>
#include <system_error>

namespace switchu::manager {
namespace {

bool regularFileExists(const char* path) {
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec) && !ec;
}

ToggleResult failure(ToggleError error, int detail,
                     const SwitchUInstallation& installation) {
    return {false, error, detail, installation.inspect()};
}

} // namespace

InstallationSnapshot SwitchUInstallation::inspect() const {
    const bool active = regularFileExists(kActiveOverride);
    const bool disabledFile = regularFileExists(kDisabledOverride);
    const bool movedAside = regularFileExists(
        (std::string(kOverrideDirOff) + "/exefs.nsp").c_str());
    const bool disabled = disabledFile || movedAside;

    InstallationSnapshot snapshot;
    snapshot.menuPayloadPresent = regularFileExists(kMenuMain)
        && regularFileExists(kMenuNpdm);
    snapshot.duplicateOverride = (active && disabled) || (disabledFile && movedAside);

    // Atmosphere loads HomeNX whenever the active exefs.nsp exists, ignoring
    // any stale exefs.nsp.disabled or -homenx-off backup left behind after a
    // CFW/SD update. Treat active as Enabled so NXToggle never locks the user
    // out of disabling HomeNX; setEnabled() cleans up stale duplicates safely.
    if (active)
        snapshot.state = InstallationState::Enabled;
    else if (disabled)
        snapshot.state = InstallationState::Disabled;
    else
        snapshot.state = InstallationState::Missing;
    return snapshot;
}

ToggleResult SwitchUInstallation::setEnabled(bool enabled) const {
    const InstallationSnapshot before = inspect();
    const InstallationState required = enabled
        ? InstallationState::Disabled
        : InstallationState::Enabled;
    if (before.state != required) {
        switchu::FileLog::log("[toggle] refused target=%s state=%u",
                              enabled ? "enabled" : "disabled",
                              static_cast<unsigned>(before.state));
        return failure(ToggleError::InvalidState, 0, *this);
    }
    if (enabled && !before.menuPayloadPresent) {
        switchu::FileLog::log("[toggle] refused enable: external menu payload missing");
        return failure(ToggleError::MissingMenuPayload, 0, *this);
    }

    std::string source = enabled ? kDisabledOverride : kActiveOverride;
    std::string destination = enabled ? kActiveOverride : kDisabledOverride;
    std::error_code ec;
    bool movedWholeFolder = false;
    bool movedFromOffFolder = false;

    if (enabled) {
        if (!regularFileExists(kDisabledOverride)) {
            // Disabled by moving the folder aside: move it back. If the target
            // directory already exists (e.g. recreated empty), move the file inside.
            std::error_code dirEc;
            if (std::filesystem::exists(kOverrideDir, dirEc) && !dirEc) {
                source = std::string(kOverrideDirOff) + "/exefs.nsp";
                destination = kActiveOverride;
                movedFromOffFolder = true;
            } else {
                source = kOverrideDirOff;
                destination = kOverrideDir;
                movedWholeFolder = true;
            }
        }
        std::filesystem::rename(source, destination, ec);
    } else {
        // On Horizon OS, renaming over an existing file fails with EEXIST.
        // Remove any stale exefs.nsp.disabled copy before disabling the active one.
        std::error_code cleanupEc;
        if (std::filesystem::exists(kDisabledOverride, cleanupEc) && !cleanupEc) {
            std::filesystem::remove(kDisabledOverride, cleanupEc);
            switchu::FileLog::log("[toggle] removed stale disabled override ec=%d",
                                  cleanupEc.value());
        }
        std::filesystem::rename(source, destination, ec);
        if (ec) {
            switchu::FileLog::log("[toggle] file rename failed ec=%d, moving the folder", ec.value());
            cleanupEc.clear();
            if (std::filesystem::exists(kOverrideDirOff, cleanupEc) && !cleanupEc) {
                std::filesystem::remove_all(kOverrideDirOff, cleanupEc);
                switchu::FileLog::log("[toggle] removed stale off folder ec=%d",
                                      cleanupEc.value());
            }
            ec.clear();
            source = kOverrideDir;
            destination = kOverrideDirOff;
            movedWholeFolder = true;
            std::filesystem::rename(source, destination, ec);
        }
    }

    if (ec) {
        switchu::FileLog::log("[toggle] rename FAIL target=%s ec=%d",
                              enabled ? "enabled" : "disabled", ec.value());
        return failure(ToggleError::RenameFailed, ec.value(), *this);
    }

    const InstallationSnapshot renamed = inspect();
    const InstallationState expected = enabled
        ? InstallationState::Enabled
        : InstallationState::Disabled;
    if (renamed.state != expected) {
        switchu::FileLog::log("[toggle] verification FAIL expected=%u actual=%u",
                              static_cast<unsigned>(expected),
                              static_cast<unsigned>(renamed.state));
        ec.clear();
        std::filesystem::rename(destination, source, ec);
        fsdevCommitDevice("sdmc");
        return failure(ec ? ToggleError::RollbackFailed
                          : ToggleError::VerificationFailed,
                       ec.value(), *this);
    }

    // Clean up any leftover -homenx-off folder after the toggle is verified.
    if (!movedWholeFolder) {
        std::error_code cleanupEc;
        if (movedFromOffFolder) {
            std::filesystem::remove(kOverrideDirOff, cleanupEc);
        } else if (std::filesystem::exists(kOverrideDirOff, cleanupEc) && !cleanupEc) {
            std::filesystem::remove_all(kOverrideDirOff, cleanupEc);
            switchu::FileLog::log("[toggle] cleaned leftover off folder ec=%d",
                                  cleanupEc.value());
        }
    }

    // HomeNX: the SD card isn't a journaled save, so a failing "commit" here
    // doesn't mean the rename is lost. SwitchU rolled back on it, which left
    // the frontend impossible to turn off; just log it.
    const Result commitResult = fsdevCommitDevice("sdmc");
    if (R_FAILED(commitResult))
        switchu::FileLog::log("[toggle] SD commit rc=0x%X (ignored)", commitResult);

    switchu::FileLog::log("[toggle] success target=%s",
                          enabled ? "enabled" : "disabled");
    return {true, ToggleError::None, 0, inspect()};
}

} // namespace switchu::manager
