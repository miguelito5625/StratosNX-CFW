using System.IO;

namespace AutoXciMerger.Models;

public enum ContentRole
{
    Base,
    Update,
    Dlc
}

public sealed class ContentEntry
{
    public string ContentId { get; init; } = string.Empty;
    public string BaseTitleId { get; init; } = string.Empty;
    public ContentRole Role { get; init; }
    public string? Name { get; init; }
    public string? Editor { get; init; }
    public string? DisplayVersion { get; init; }
    public string? ContentTypeRaw { get; init; }
    public uint VersionNumeric { get; init; }
    public int? DlcNumber { get; init; }
    public long? UncompressedSizeBytes { get; init; }
}

public sealed class SwitchPackageInfo
{
    public bool IsValid { get; init; }
    public string FilePath { get; init; } = string.Empty;
    public string FileName => Path.GetFileName(FilePath);
    public string Format { get; init; } = string.Empty; // XCI, NSP, NSZ, XCZ
    public long FileSizeBytes { get; init; }
    public long? ReportedUncompressedBytes { get; init; }
    public string? ErrorMessage { get; init; }

    public string PrimaryBaseTitleId { get; init; } = string.Empty;
    public List<string> AllBaseTitleIds { get; init; } = new();
    public bool IsMultiGame => AllBaseTitleIds.Count > 1;

    public List<ContentEntry> Entries { get; init; } = new();

    public bool HasBase => Entries.Any(e => e.Role == ContentRole.Base);
    public bool HasUpdate => Entries.Any(e => e.Role == ContentRole.Update);
    public bool HasDlc => Entries.Any(e => e.Role == ContentRole.Dlc);

    public ContentRole PrimaryRole =>
        HasBase ? ContentRole.Base : (HasUpdate ? ContentRole.Update : ContentRole.Dlc);

    public bool IsCompressed =>
        Format.Equals("NSZ", StringComparison.OrdinalIgnoreCase) ||
        Format.Equals("XCZ", StringComparison.OrdinalIgnoreCase);

    public long EstimatedUncompressedBytes =>
        ReportedUncompressedBytes.HasValue && ReportedUncompressedBytes.Value > 0
            ? ReportedUncompressedBytes.Value
            : FileSizeBytes;

    public bool HasExactSizeEstimate =>
        !IsCompressed || (ReportedUncompressedBytes.HasValue && ReportedUncompressedBytes.Value > 0);

    public string? BestTitleName
    {
        get
        {
            var baseName = Entries.FirstOrDefault(e => e.Role == ContentRole.Base && !string.IsNullOrWhiteSpace(e.Name))?.Name;
            if (!string.IsNullOrWhiteSpace(baseName)) return baseName.Trim();

            var updName = Entries.FirstOrDefault(e => e.Role == ContentRole.Update && !string.IsNullOrWhiteSpace(e.Name))?.Name;
            if (!string.IsNullOrWhiteSpace(updName)) return updName.Trim();

            return Entries.FirstOrDefault(e => !string.IsNullOrWhiteSpace(e.Name))?.Name?.Trim();
        }
    }

    public ContentEntry? PrimaryBaseEntry => Entries.FirstOrDefault(e => e.Role == ContentRole.Base);

    public ContentEntry? BestUpdateEntry =>
        Entries.Where(e => e.Role == ContentRole.Update)
               .OrderByDescending(e => e.VersionNumeric)
               .FirstOrDefault();

    public List<ContentEntry> DlcEntries =>
        Entries.Where(e => e.Role == ContentRole.Dlc).ToList();
}

public sealed class InputExpansionResult
{
    public List<string> FilePaths { get; init; } = new();
    public int FoldersAdded { get; init; }
    public int DirectFilesAdded { get; init; }
    public List<string> IgnoredItems { get; init; } = new();
}
