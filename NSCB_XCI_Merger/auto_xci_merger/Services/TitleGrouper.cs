using System.Globalization;
using System.Windows.Media;
using AutoXciMerger.Models;

namespace AutoXciMerger.Services;

public static class TitleGrouper
{
    private static readonly Color[] AccentPalette =
    {
        Color.FromRgb(20, 184, 166),  // Teal
        Color.FromRgb(59, 130, 246),  // Blue
        Color.FromRgb(139, 92, 246),  // Violet
        Color.FromRgb(16, 185, 129),  // Emerald
        Color.FromRgb(236, 72, 153),  // Pink
        Color.FromRgb(245, 158, 11),  // Amber
        Color.FromRgb(14, 165, 233),  // Sky
        Color.FromRgb(99, 102, 241),  // Indigo
    };

    public static List<GameGroup> GroupPackages(IEnumerable<SwitchPackageInfo> packages)
    {
        var validPackages = packages.Where(p => p.IsValid && !string.IsNullOrWhiteSpace(p.PrimaryBaseTitleId)).ToList();
        var byBaseId = new Dictionary<string, List<SwitchPackageInfo>>(StringComparer.OrdinalIgnoreCase);

        foreach (var pkg in validPackages)
        {
            var bid = pkg.PrimaryBaseTitleId.ToUpperInvariant();
            if (!byBaseId.TryGetValue(bid, out var list))
            {
                list = new List<SwitchPackageInfo>();
                byBaseId[bid] = list;
            }

            if (!list.Any(existing => existing.FilePath.Equals(pkg.FilePath, StringComparison.OrdinalIgnoreCase)))
                list.Add(pkg);
        }

        var groups = new List<GameGroup>();
        foreach (var (baseId, items) in byBaseId)
        {
            groups.Add(BuildGroup(baseId, items));
        }

        // Order: Ready games first (alphabetical), then MissingBase warnings (alphabetical)
        return groups
            .OrderByDescending(g => g.HasBase)
            .ThenBy(g => g.TitleName, StringComparer.OrdinalIgnoreCase)
            .ToList();
    }

    private static GameGroup BuildGroup(string baseId, List<SwitchPackageInfo> items)
    {
        var group = new GameGroup
        {
            BaseTitleId = baseId,
            PlaceholderAccentColor = PickAccentColor(baseId)
        };
        group.AllScannedFiles.AddRange(items);

        // Warn if any dropped file is already a multi-game container
        foreach (var multi in items.Where(i => i.IsMultiGame))
        {
            group.Warnings.Add(
                $"'{multi.FileName}' contiene múltiples Title IDs ({string.Join(", ", multi.AllBaseTitleIds)}).");
        }

        // 1. Select Base file
        var baseCandidates = items
            .Where(i => i.HasBase)
            .OrderByDescending(i => i.PrimaryBaseEntry?.VersionNumeric ?? 0)
            .ThenByDescending(i => FormatPreferenceScore(i.Format))
            .ThenByDescending(i => i.EstimatedUncompressedBytes)
            .ToList();

        if (baseCandidates.Count > 0)
        {
            group.SelectedBase = baseCandidates[0];
            if (baseCandidates.Count > 1)
            {
                group.SupersededBases.AddRange(baseCandidates.Skip(1));
                group.Warnings.Add(
                    $"{baseCandidates.Count} archivos BASE detectados — usando {group.SelectedBase.FileName}.");
            }
        }

        // 2. Select newest Update (comparing standalone update files & any update embedded in the Base file)
        var embeddedUpd = group.SelectedBase?.BestUpdateEntry;
        var standaloneUpdates = items
            .Where(i => !i.HasBase && i.HasUpdate)
            .OrderByDescending(i => i.BestUpdateEntry?.VersionNumeric ?? 0)
            .ThenByDescending(i => ParseSemVerTuple(i.BestUpdateEntry?.DisplayVersion))
            .ThenByDescending(i => FormatPreferenceScore(i.Format))
            .ThenByDescending(i => i.EstimatedUncompressedBytes)
            .ToList();

        if (standaloneUpdates.Count > 0)
        {
            var newestStandalone = standaloneUpdates[0];
            var newestStandaloneVer = newestStandalone.BestUpdateEntry?.VersionNumeric ?? 0;
            var embeddedVer = embeddedUpd?.VersionNumeric ?? 0;

            if (embeddedUpd != null && embeddedVer >= newestStandaloneVer && embeddedVer > 0)
            {
                // Base container already includes an update at least as new
                group.SupersededUpdates.AddRange(standaloneUpdates);
                var embLabel = FormatVersionLabel(embeddedUpd.DisplayVersion, embeddedVer);
                group.Warnings.Add(
                    $"El archivo base ya incluye un update igual o más reciente ({embLabel}); se omitieron {standaloneUpdates.Count} update(s) antiguos.");
            }
            else
            {
                group.SelectedUpdate = newestStandalone;
                if (standaloneUpdates.Count > 1)
                {
                    group.SupersededUpdates.AddRange(standaloneUpdates.Skip(1));
                    var chosenVer = FormatVersionLabel(
                        newestStandalone.BestUpdateEntry?.DisplayVersion,
                        newestStandaloneVer);
                    group.Warnings.Add(
                        $"{standaloneUpdates.Count} versiones de update detectadas — se seleccionó automáticamente la más reciente ({chosenVer}).");
                }
            }
        }

        // 3. Collect DLCs (deduplicating by DLC ContentId, keeping newest version of each DLC)
        var embeddedDlcVersions = new Dictionary<string, uint>(StringComparer.OrdinalIgnoreCase);
        if (group.SelectedBase != null)
        {
            foreach (var dlc in group.SelectedBase.DlcEntries)
            {
                if (!embeddedDlcVersions.TryGetValue(dlc.ContentId, out var prev) || dlc.VersionNumeric > prev)
                    embeddedDlcVersions[dlc.ContentId] = dlc.VersionNumeric;
            }
        }

        var standaloneDlcFiles = items.Where(i => !i.HasBase && !i.HasUpdate && i.HasDlc).ToList();
        var bestFileByDlcId = new Dictionary<string, (SwitchPackageInfo Pkg, uint Ver)>(StringComparer.OrdinalIgnoreCase);
        int duplicateDlcSkipped = 0;

        foreach (var pkg in standaloneDlcFiles)
        {
            foreach (var entry in pkg.DlcEntries)
            {
                if (embeddedDlcVersions.TryGetValue(entry.ContentId, out var embVer) && embVer >= entry.VersionNumeric)
                {
                    duplicateDlcSkipped++;
                    continue;
                }

                if (!bestFileByDlcId.TryGetValue(entry.ContentId, out var current))
                {
                    bestFileByDlcId[entry.ContentId] = (pkg, entry.VersionNumeric);
                }
                else if (entry.VersionNumeric > current.Ver ||
                         (entry.VersionNumeric == current.Ver && FormatPreferenceScore(pkg.Format) > FormatPreferenceScore(current.Pkg.Format)))
                {
                    bestFileByDlcId[entry.ContentId] = (pkg, entry.VersionNumeric);
                    duplicateDlcSkipped++;
                }
                else
                {
                    duplicateDlcSkipped++;
                }
            }
        }

        var selectedDlcFiles = bestFileByDlcId.Values
            .Select(v => v.Pkg)
            .Distinct()
            .OrderBy(p => p.FileName, StringComparer.OrdinalIgnoreCase)
            .ToList();

        group.SelectedDlcs.AddRange(selectedDlcFiles);

        if (duplicateDlcSkipped > 0)
        {
            group.Warnings.Add($"Se omitieron {duplicateDlcSkipped} DLC(s) duplicados o ya incluidos.");
        }

        // Total distinct DLC content IDs across Base + Selected DLC files
        var allDlcIds = new HashSet<string>(embeddedDlcVersions.Keys, StringComparer.OrdinalIgnoreCase);
        foreach (var dlcId in bestFileByDlcId.Keys)
            allDlcIds.Add(dlcId);
        group.TotalDlcCount = allDlcIds.Count;

        // 4. Resolve Title Name
        group.TitleName = ResolveBestTitleName(group, items);

        // 5. Build clean badge summaries matching NSCB Desktop style
        if (group.SelectedBase != null)
        {
            var baseEntry = group.SelectedBase.PrimaryBaseEntry;
            var baseVer = FormatVersionLabel(baseEntry?.DisplayVersion, baseEntry?.VersionNumeric ?? 0, defaultToV1: true);
            var baseSize = GameGroup.FormatBytes(group.SelectedBase.FileSizeBytes);
            group.BaseSummary = $"{group.SelectedBase.Format} • {baseVer} ({baseSize})";
        }

        if (group.SelectedUpdate != null)
        {
            var updEntry = group.SelectedUpdate.BestUpdateEntry;
            var updVer = FormatVersionLabel(updEntry?.DisplayVersion, updEntry?.VersionNumeric ?? 0);
            var updSize = GameGroup.FormatBytes(group.SelectedUpdate.FileSizeBytes);
            group.UpdateSummary = $"{group.SelectedUpdate.Format} • {updVer} ({updSize})";
        }
        else if (embeddedUpd != null)
        {
            var updVer = FormatVersionLabel(embeddedUpd.DisplayVersion, embeddedUpd.VersionNumeric);
            group.UpdateSummary = $"Incluido • {updVer}";
        }

        if (group.TotalDlcCount > 0)
        {
            var dlcWord = group.TotalDlcCount == 1 ? "1 DLC" : $"{group.TotalDlcCount} DLCs";
            if (group.SelectedDlcs.Count > 0)
            {
                var formats = group.SelectedDlcs.Select(d => d.Format).Distinct(StringComparer.OrdinalIgnoreCase).ToList();
                var fmtLabel = formats.Count == 1 ? formats[0] : string.Join("/", formats);
                var totalDlcFileSize = group.SelectedDlcs.Sum(d => d.FileSizeBytes);
                group.DlcSummary = $"{fmtLabel} • {dlcWord} ({GameGroup.FormatBytes(totalDlcFileSize)})";
            }
            else
            {
                group.DlcSummary = $"Incluido • {dlcWord}";
            }
        }

        // 6. Estimate final Super XCI output size
        long totalEstimated = 0;
        bool approx = false;

        var selectedPackages = new List<SwitchPackageInfo>();
        if (group.SelectedBase != null) selectedPackages.Add(group.SelectedBase);
        if (group.SelectedUpdate != null) selectedPackages.Add(group.SelectedUpdate);
        selectedPackages.AddRange(group.SelectedDlcs);

        foreach (var pkg in selectedPackages)
        {
            totalEstimated += pkg.EstimatedUncompressedBytes;
            if (!pkg.HasExactSizeEstimate)
                approx = true;
        }

        group.EstimatedOutputBytes = totalEstimated;
        group.HasApproximateSize = approx;

        // 7. Initial status
        if (!group.HasBase)
        {
            group.Status = GameCardStatus.MissingBase;
            group.Warnings.Insert(0, "Update/DLC huérfano sin juego base — se omitirá al convertir.");
        }
        else
        {
            group.Status = GameCardStatus.Ready;
        }

        return group;
    }

    private static string ResolveBestTitleName(GameGroup group, List<SwitchPackageInfo> items)
    {
        if (!string.IsNullOrWhiteSpace(group.SelectedBase?.BestTitleName))
            return group.SelectedBase.BestTitleName!;

        if (!string.IsNullOrWhiteSpace(group.SelectedUpdate?.BestTitleName))
            return group.SelectedUpdate.BestTitleName!;

        var any = items.FirstOrDefault(i => !string.IsNullOrWhiteSpace(i.BestTitleName))?.BestTitleName;
        if (!string.IsNullOrWhiteSpace(any))
            return any!;

        return $"Switch Title {group.BaseTitleId}";
    }

    private static int FormatPreferenceScore(string format) => format.ToUpperInvariant() switch
    {
        "XCI" => 4,
        "NSP" => 3,
        "XCZ" => 2,
        "NSZ" => 1,
        _ => 0
    };

    private static string FormatVersionLabel(string? displayVersion, uint numericVersion, bool defaultToV1 = false)
    {
        if (!string.IsNullOrWhiteSpace(displayVersion))
        {
            var trimmed = displayVersion.Trim();
            return trimmed.StartsWith('v') || trimmed.StartsWith('V') ? trimmed : $"v{trimmed}";
        }

        if (numericVersion > 0)
            return $"v{numericVersion}";

        return defaultToV1 ? "v1.0.0" : "v0";
    }

    private static (int Major, int Minor, int Patch, int Build) ParseSemVerTuple(string? ver)
    {
        if (string.IsNullOrWhiteSpace(ver)) return (0, 0, 0, 0);
        var clean = ver.Trim().TrimStart('v', 'V');
        var parts = clean.Split('.', StringSplitOptions.RemoveEmptyEntries);

        int Get(int idx)
        {
            if (idx >= parts.Length) return 0;
            var digits = new string(parts[idx].TakeWhile(char.IsDigit).ToArray());
            return int.TryParse(digits, NumberStyles.Integer, CultureInfo.InvariantCulture, out var n) ? n : 0;
        }

        return (Get(0), Get(1), Get(2), Get(3));
    }

    private static Color PickAccentColor(string baseId)
    {
        unchecked
        {
            uint hash = 2166136261;
            foreach (var ch in baseId)
            {
                hash ^= ch;
                hash *= 16777619;
            }
            return AccentPalette[hash % AccentPalette.Length];
        }
    }
}
