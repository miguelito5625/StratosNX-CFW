#include "InstalledAppsFilter.hpp"
#include <switchu/ns_ext.hpp>

#ifdef __SWITCH__
#include <switch.h>
#endif

#include <unordered_set>

namespace xciflow {
namespace {

inline std::uint64_t baseTitleId(std::uint64_t tid) {
    return tid & ~0xFFFULL;
}

std::unordered_set<std::uint64_t> queryGameCardStorageBaseIds() {
    std::unordered_set<std::uint64_t> out;
#ifdef __SWITCH__
    if (R_SUCCEEDED(ncmInitialize())) {
        NcmContentMetaDatabase gcDb{};
        if (R_SUCCEEDED(ncmOpenContentMetaDatabase(&gcDb, NcmStorageId_GameCard))) {
            NcmApplicationContentMetaKey keys[32]{};
            s32 total = 0, written = 0;
            if (R_SUCCEEDED(ncmContentMetaDatabaseListApplication(
                    &gcDb, &total, &written, keys, 32, NcmContentMetaType_Application))) {
                for (s32 i = 0; i < written; ++i) {
                    const std::uint64_t appId = baseTitleId(keys[i].application_id);
                    const std::uint64_t keyId = baseTitleId(keys[i].key.id);
                    if (appId) out.insert(appId);
                    if (keyId) out.insert(keyId);
                }
            }
            ncmContentMetaDatabaseClose(&gcDb);
        }
        ncmExit();
    }
#endif
    return out;
}

} // namespace

std::vector<cards::Game> filterInstalledApps(const std::vector<cards::Game>& rawGames,
                                             std::uint64_t mountedXciTitleId,
                                             const std::vector<cards::Game>& xciCatalog) {
    using namespace switchu::ns;

    const std::uint64_t mountedBase = baseTitleId(mountedXciTitleId);

    std::unordered_set<std::uint64_t> xciBaseIds;
    xciBaseIds.reserve(xciCatalog.size());
    for (const cards::Game& x : xciCatalog) {
        if (x.xciTitleId != 0) xciBaseIds.insert(baseTitleId(x.xciTitleId));
    }

    // Check if any entry lacks ns view flags; only query NCM GameCard DB if needed.
    bool anyMissingFlags = false;
    for (const cards::Game& g : rawGames) {
        if (g.flags == 0) {
            anyMissingFlags = true;
            break;
        }
    }
    const std::unordered_set<std::uint64_t> ncmGcIds =
        anyMissingFlags ? queryGameCardStorageBaseIds() : std::unordered_set<std::uint64_t>{};

    std::vector<cards::Game> out;
    out.reserve(rawGames.size());

    for (const cards::Game& g : rawGames) {
        // Installed HOS applications & NSP forwarders only (exclude .nro, system actions, XCI entries).
        if (g.id == 0 || !g.path.empty() || !g.action.empty() || g.isXci())
            continue;

        const std::uint64_t bid = baseTitleId(g.id);

        // Layer 1: Native HOS GameCard flags (covers physical + virtual XCI mounts and residual records).
        if ((g.flags & AppViewFlag_IsGameCard) != 0 ||
            (g.flags & AppViewFlag_IsGameCardInserted) != 0) {
            continue;
        }

        // Layer 2: Active sysmodule VGC mounted Title ID (prevents race windows while ns refreshes).
        if (mountedBase != 0 && bid == mountedBase) {
            continue;
        }

        // Layer 3: Direct NcmStorageId_GameCard fallback when view flags were unavailable.
        if (!ncmGcIds.empty() && ncmGcIds.count(bid) > 0) {
            continue;
        }

        // Layer 4: Cross-check against XCI catalog for residual ghost records without installed base content.
        if (xciBaseIds.count(bid) > 0) {
            const bool hasInstalledContent = (g.flags & AppViewFlag_HasContentsInstalled) != 0;
            const bool canLaunch = (g.flags & AppViewFlag_CanLaunch) != 0;
            if (!hasInstalledContent || !canLaunch) {
                continue;
            }
        }

        out.push_back(g);
    }

    return out;
}

std::vector<cards::Game> filterAppletNroApps(const std::vector<cards::Game>& rawHomebrew) {
    std::vector<cards::Game> out;
    out.reserve(rawHomebrew.size());
    for (const cards::Game& g : rawHomebrew) {
        if (g.path.empty() || !g.action.empty() || g.isXci())
            continue;
        out.push_back(g);
    }
    return out;
}

} // namespace xciflow
