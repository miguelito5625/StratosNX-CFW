#pragma once

#include <switch.h>
#include <cstdint>
#include <functional>
#include <string>

namespace switchu::daemon {

enum class QuickHomeAction {
    ResumeApp,
    CloseAndOpenFullHome,
    AppExited,
    Sleep,
    Reboot,
    Shutdown,
};

struct QuickHomeContext {
    uint64_t titleId = 0;
    std::string appName;
    bool darkTheme = true;
    uint8_t batteryPercent = 100;
    bool charging = false;
    bool isHblOverride = false;
    bool isBorrowedHost = false;
};

struct QuickHomeCallbacks {
    // Returns true if the suspended application exited on its own.
    std::function<bool()> checkAppFinished;
    // Pumps applet/general messages while overlay is visible.
    // Sets outHomePressed=true on HOME press (msg=20 / sams=2) and
    // outPowerAction to Sleep/Reboot/Shutdown if a system power event arrived.
    std::function<void(bool& outHomePressed, QuickHomeAction& outPowerAction)> pumpMessages;
    // Refreshes battery percent & charging status (pure PSM IPC, zero SD I/O).
    std::function<void(uint8_t& outPercent, bool& outCharging)> queryBattery;
    // Optional hook invoked right before closing the overlay when the user chooses
    // CloseAndOpenFullHome, so the "Closing app..." banner stays visible on screen
    // while daemon::app::terminateWithin() runs.
    std::function<void()> performAppClose;
};

// Native qlaunch (0100000000001000) floating Quick-HOME modal rendered directly
// through vi:m + nvdrv:s (640x420 RGBA4444 linear framebuffer, 100% RAM,
// 0 sdmc: I/O, 0 PhotoViewer launch, 0 loader/deko3d/SDL2).
//
// Keeps Homebrew / NRO / HBMenu / Tinfoil applications safely paused in
// background without deadlocking Horizon OS fsp-srv/exFAT or am, letting the
// user resume intact with [A]/[B]/[HOME] or cleanly close the app first and
// jump into Full Launcher Mod with [X].
class QuickHomeOverlay {
public:
    static QuickHomeAction run(const QuickHomeContext& ctx,
                               const QuickHomeCallbacks& callbacks,
                               bool& outPresented);
};

} // namespace switchu::daemon
