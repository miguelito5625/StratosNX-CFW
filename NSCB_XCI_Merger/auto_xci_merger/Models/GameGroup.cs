using System.ComponentModel;
using System.Runtime.CompilerServices;
using System.Windows.Media;

namespace AutoXciMerger.Models;

public enum GameCardStatus
{
    Ready,
    MissingBase,
    Queued,
    Processing,
    Completed,
    Failed,
    Cancelled,
    Skipped
}

public sealed class GameGroup : INotifyPropertyChanged
{
    private string _titleName = string.Empty;
    private ImageSource? _iconImage;
    private GameCardStatus _status = GameCardStatus.Ready;
    private string _statusDetail = string.Empty;
    private string? _outputFilePath;
    private double _itemProgress;

    public string BaseTitleId { get; init; } = string.Empty;

    public string TitleName
    {
        get => _titleName;
        set
        {
            if (_titleName != value)
            {
                _titleName = value;
                OnPropertyChanged();
                OnPropertyChanged(nameof(Monogram));
                OnPropertyChanged(nameof(OutputFileName));
                OnPropertyChanged(nameof(OutputPreviewLine));
            }
        }
    }

    public string Monogram
    {
        get
        {
            if (string.IsNullOrWhiteSpace(TitleName)) return "NX";
            var words = TitleName.Split(new[] { ' ', ':', '-', '_' }, StringSplitOptions.RemoveEmptyEntries);
            if (words.Length >= 2)
            {
                var c1 = char.ToUpperInvariant(words[0][0]);
                var c2 = char.ToUpperInvariant(words[1][0]);
                return $"{c1}{c2}";
            }
            return TitleName.Length >= 2
                ? TitleName[..2].ToUpperInvariant()
                : TitleName.ToUpperInvariant();
        }
    }

    public Color PlaceholderAccentColor { get; init; }

    public ImageSource? IconImage
    {
        get => _iconImage;
        set
        {
            if (!ReferenceEquals(_iconImage, value))
            {
                _iconImage = value;
                OnPropertyChanged();
                OnPropertyChanged(nameof(HasIconImage));
            }
        }
    }

    public bool HasIconImage => IconImage != null;

    // Selected files to pass to nscb_rust
    public SwitchPackageInfo? SelectedBase { get; set; }
    public SwitchPackageInfo? SelectedUpdate { get; set; }
    public List<SwitchPackageInfo> SelectedDlcs { get; init; } = new();

    // All files scanned under this BaseTitleId (including superseded updates/duplicates)
    public List<SwitchPackageInfo> AllScannedFiles { get; init; } = new();
    public List<SwitchPackageInfo> SupersededUpdates { get; init; } = new();
    public List<SwitchPackageInfo> SupersededBases { get; init; } = new();
    public List<string> Warnings { get; init; } = new();

    public bool HasBase => SelectedBase != null;
    public bool HasUpdate => SelectedUpdate != null || (SelectedBase?.HasUpdate ?? false);
    public int TotalDlcCount { get; set; }
    public bool HasDlc => TotalDlcCount > 0;

    // Display summaries for badges
    public string BaseSummary { get; set; } = string.Empty;
    public string UpdateSummary { get; set; } = string.Empty;
    public string DlcSummary { get; set; } = string.Empty;

    public long EstimatedOutputBytes { get; set; }
    public bool HasApproximateSize { get; set; }

    public bool HasWarnings => Warnings.Count > 0;
    public string WarningSummary => string.Join("  •  ", Warnings);

    public string ComponentsTag
    {
        get
        {
            var parts = new List<string>();
            if (HasBase) parts.Add("Base");
            if (HasUpdate) parts.Add("UPD");
            if (HasDlc) parts.Add("DLC");
            return parts.Count > 0 ? string.Join("+", parts) : "SinBase";
        }
    }

    public string OutputFileName =>
        $"{SanitizeFileName(TitleName)} [{BaseTitleId}] ({ComponentsTag}).xci";

    public string OutputPreviewLine
    {
        get
        {
            if (!HasBase)
            {
                return "→ Requiere archivo BASE para generar un Super XCI jugable";
            }
            var prefix = HasApproximateSize ? "~" : string.Empty;
            return $"→ Output: {OutputFileName} ({prefix}{FormatBytes(EstimatedOutputBytes)})";
        }
    }

    public IReadOnlyList<string> OrderedMergeInputPaths
    {
        get
        {
            var list = new List<string>();
            var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

            void AddIfPresent(SwitchPackageInfo? pkg)
            {
                if (pkg != null && seen.Add(pkg.FilePath))
                    list.Add(pkg.FilePath);
            }

            AddIfPresent(SelectedBase);
            AddIfPresent(SelectedUpdate);
            foreach (var dlc in SelectedDlcs)
                AddIfPresent(dlc);

            return list;
        }
    }

    public int MergeInputFileCount => OrderedMergeInputPaths.Count;

    public GameCardStatus Status
    {
        get => _status;
        set
        {
            if (_status != value)
            {
                _status = value;
                OnPropertyChanged();
                OnPropertyChanged(nameof(StatusLabel));
                OnPropertyChanged(nameof(CanRemove));
                OnPropertyChanged(nameof(IsProcessing));
            }
        }
    }

    public string StatusDetail
    {
        get => _statusDetail;
        set
        {
            if (_statusDetail != value)
            {
                _statusDetail = value;
                OnPropertyChanged();
                OnPropertyChanged(nameof(HasStatusDetail));
            }
        }
    }

    public bool HasStatusDetail => !string.IsNullOrWhiteSpace(StatusDetail);

    public string? OutputFilePath
    {
        get => _outputFilePath;
        set
        {
            if (_outputFilePath != value)
            {
                _outputFilePath = value;
                OnPropertyChanged();
            }
        }
    }

    public double ItemProgress
    {
        get => _itemProgress;
        set
        {
            if (Math.Abs(_itemProgress - value) > 0.01)
            {
                _itemProgress = value;
                OnPropertyChanged();
            }
        }
    }

    public bool CanRemove => Status is GameCardStatus.Ready or GameCardStatus.MissingBase;

    public bool IsProcessing => Status == GameCardStatus.Processing;

    public string StatusLabel => Status switch
    {
        GameCardStatus.Ready => "Listo",
        GameCardStatus.MissingBase => "Sin juego base",
        GameCardStatus.Queued => "En cola",
        GameCardStatus.Processing => "Fusionando...",
        GameCardStatus.Completed => "Completado",
        GameCardStatus.Failed => "Error",
        GameCardStatus.Cancelled => "Cancelado",
        GameCardStatus.Skipped => "Omitido",
        _ => "Listo"
    };

    public static string SanitizeFileName(string rawName)
    {
        if (string.IsNullOrWhiteSpace(rawName)) return "Switch Game";

        var cleaned = rawName
            .Replace("™", string.Empty)
            .Replace("®", string.Empty)
            .Replace(": ", " - ")
            .Replace(':', '-')
            .Replace('/', '-')
            .Replace('\\', '-')
            .Replace('*', ' ')
            .Replace('?', ' ')
            .Replace('"', '\'')
            .Replace('<', '(')
            .Replace('>', ')')
            .Replace('|', '-');

        var invalid = System.IO.Path.GetInvalidFileNameChars();
        var chars = cleaned.Where(c => !invalid.Contains(c) && !char.IsControl(c)).ToArray();
        cleaned = new string(chars).Trim().TrimEnd('.');

        while (cleaned.Contains("  "))
            cleaned = cleaned.Replace("  ", " ");

        if (cleaned.Length > 120)
            cleaned = cleaned[..120].Trim().TrimEnd('.');

        return string.IsNullOrWhiteSpace(cleaned) ? "Switch Game" : cleaned;
    }

    public static string FormatBytes(long bytes)
    {
        if (bytes < 0) bytes = 0;
        const double kb = 1024.0;
        const double mb = kb * 1024.0;
        const double gb = mb * 1024.0;

        if (bytes >= gb) return $"{bytes / gb:0.##} GB";
        if (bytes >= mb) return $"{bytes / mb:0.#} MB";
        if (bytes >= kb) return $"{bytes / kb:0.#} KB";
        return $"{bytes} B";
    }

    public event PropertyChangedEventHandler? PropertyChanged;

    private void OnPropertyChanged([CallerMemberName] string? propertyName = null) =>
        PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(propertyName));
}
