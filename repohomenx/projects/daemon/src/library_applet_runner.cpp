#include "library_applet_runner.hpp"

#include <switch/applets/libapplet.h>
#include <switchu/file_log.hpp>

namespace switchu::daemon {
namespace {

class HolderGuard final {
public:
    AppletHolder holder{};
    bool created = false;
    bool started = false;

    ~HolderGuard() {
        if (created)
            appletHolderClose(&holder);
    }
};

Result exitReasonResult(LibAppletExitReason reason) {
    // Closing a settings-style applet with B/HOME reports Canceled even
    // though ownership is restored normally. It is a user outcome, not a
    // platform failure that should survive into the next menu session.
    return reason == LibAppletExitReason_Normal || reason == LibAppletExitReason_Canceled
        ? 0
        : MAKERESULT(Module_Libnx, LibnxError_LibAppletBadExit);
}

} // namespace

Result runLibraryApplet(const LibraryAppletRequest& request,
                        LibraryAppletPump pump,
                        LibraryAppletExitRequested exitRequested,
                        Event* extraWakeEvent) {
    if (request.id == AppletId_None ||
        (request.inputCount != 0 && request.inputs == nullptr)) {
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    }

    switchu::FileLog::log("[applet] %s create id=0x%X version=0x%X inputs=%zu",
                          request.name, static_cast<unsigned>(request.id),
                          request.version, request.inputCount);

    HolderGuard guard;
    Result rc = appletCreateLibraryApplet(
        &guard.holder, request.id, LibAppletMode_AllForeground);
    if (R_FAILED(rc)) {
        switchu::FileLog::log("[applet] %s create FAIL: 0x%X", request.name, rc);
        return rc;
    }
    guard.created = true;

    if (request.pushCommonArgs) {
        LibAppletArgs commonArgs{};
        libappletArgsCreate(&commonArgs, request.version);
        libappletArgsSetPlayStartupSound(&commonArgs, request.playStartupSound);
        rc = libappletArgsPush(&commonArgs, &guard.holder);
    }

    for (std::size_t index = 0; R_SUCCEEDED(rc) && index < request.inputCount; ++index) {
        const auto& input = request.inputs[index];
        if (!input.data || input.size == 0) {
            rc = MAKERESULT(Module_Libnx, LibnxError_BadInput);
            break;
        }
        rc = libappletPushInData(&guard.holder, input.data, input.size);
    }

    if (R_FAILED(rc)) {
        switchu::FileLog::log("[applet] %s input FAIL: 0x%X", request.name, rc);
        return rc;
    }

    rc = appletHolderStart(&guard.holder);
    if (R_FAILED(rc)) {
        switchu::FileLog::log("[applet] %s start FAIL: 0x%X", request.name, rc);
        return rc;
    }
    guard.started = true;

    // Sleep until the applet changes state or a message arrives instead of
    // polling every 10 ms for as long as the applet is open. Everything the
    // pump handles (HOME, sleep, wake, SAMS) arrives on these events.
    Waiter waiters[3]{};
    s32 waiterCount = 0;
    waiters[waiterCount++] = waiterForEvent(&guard.holder.StateChangedEvent);
    if (Event* messageEvent = appletGetMessageEvent())
        waiters[waiterCount++] = waiterForEvent(messageEvent);
    if (extraWakeEvent)
        waiters[waiterCount++] = waiterForEvent(extraWakeEvent);

    bool exitWasRequested = false;
    bool wokeOnMessage = false;
    while (appletHolderActive(&guard.holder) &&
           !appletHolderCheckFinished(&guard.holder)) {
        const bool handled = pump && pump();

        if (!exitWasRequested && exitRequested && exitRequested()) {
            exitWasRequested = true;
            const bool isPhotoOrHbl = (request.id == AppletId_LibraryAppletPhotoViewer);
            const u64 graceNs = isPhotoOrHbl ? 1'500'000'000ULL : 3'000'000'000ULL;
            switchu::FileLog::log("[applet] %s HOME exit requested (grace=%lums)",
                                  request.name,
                                  static_cast<unsigned long>(graceNs / 1'000'000ULL));
            // Bounded exit: RequestExit -> wait graceNs -> Terminate -> bounded wait.
            // Never block indefinitely inside appletHolderRequestExitOrTerminate or
            // appletHolderJoin if a homebrew .nro in Album/HBMenu stalls on SD I/O.
            const Result reqRc = appletHolderRequestExit(&guard.holder);
            Result waitRc = eventWait(&guard.holder.StateChangedEvent, graceNs);
            if (R_FAILED(waitRc) || !appletHolderCheckFinished(&guard.holder)) {
                switchu::FileLog::log("[applet] %s graceful exit timed out (req=0x%X wait=0x%X); forcing terminate",
                                      request.name, reqRc, waitRc);
                const Result termRc = appletHolderTerminate(&guard.holder);
                if (R_FAILED(termRc)) {
                    switchu::FileLog::log("[applet] %s force terminate FAIL: 0x%X",
                                          request.name, termRc);
                    rc = termRc;
                } else {
                    eventWait(&guard.holder.StateChangedEvent, 1'500'000'000ULL);
                }
            }
            break;
        }

        if (handled)
            continue; // one message per pass, as before: look again at once

        // A channel event that stays signalled with nothing to pop must not
        // turn into a hot loop: back off like the old 10 ms poll.
        if (wokeOnMessage)
            svcSleepThread(10'000'000ULL);
        wokeOnMessage = false;

        // The timeout is a safety net only: a missed signal costs at most this.
        s32 signalled = -1;
        const Result waitRc = waitObjects(&signalled, waiters, waiterCount,
                                          1'000'000'000ULL);
        if (R_FAILED(waitRc) && waitRc != KERNELRESULT(TimedOut))
            svcSleepThread(10'000'000ULL); // a rejected waiter: poll as before
        else if (R_SUCCEEDED(waitRc) && signalled > 0)
            wokeOnMessage = true;
    }

    LibAppletExitReason exitReason = LibAppletExitReason_Canceled;
    if (appletHolderCheckFinished(&guard.holder) ||
        R_SUCCEEDED(eventWait(&guard.holder.StateChangedEvent, 1'500'000'000ULL))) {
        appletHolderJoin(&guard.holder);
        exitReason = appletHolderGetExitReason(&guard.holder);
    } else {
        switchu::FileLog::log("[applet] %s join wait timed out; continuing without blocking daemon",
                              request.name);
        exitReason = LibAppletExitReason_Unexpected;
    }
    if (R_SUCCEEDED(rc))
        rc = exitReasonResult(exitReason);

    // Let fsp-srv finish closing any sdmc:/exFAT handles owned by an exited
    // Album/HBMenu .nro applet before relaunching PhotoViewer (HomeNX menu).
    if (request.id == AppletId_LibraryAppletPhotoViewer) {
        svcSleepThread(60'000'000ULL);
    }

    // A canceled applet does not guarantee an output storage. Trying to pop
    // it turns a clean B/HOME return into a misleading IPC failure.
    if (R_SUCCEEDED(rc) && exitReason == LibAppletExitReason_Normal
        && request.output && request.outputSize != 0) {
        rc = libappletPopOutData(&guard.holder, request.output,
                                 request.outputSize,
                                 request.outputTransferSize);
    }

    const Result foregroundRc = appletRequestToGetForeground();
    switchu::FileLog::log(
        "[applet] %s closed reason=%d rc=0x%X module=%u desc=%u restore_fg=0x%X",
        request.name, static_cast<int>(exitReason), rc,
        R_MODULE(rc), R_DESCRIPTION(rc), foregroundRc);
    return rc;
}

} // namespace switchu::daemon
