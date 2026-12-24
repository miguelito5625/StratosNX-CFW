namespace AutoXciMerger.Models;

public sealed class BackendEnvironment
{
    public string ProjectRoot { get; init; } = string.Empty;
    public string NscbExePath { get; init; } = string.Empty;
    public string KeysPath { get; init; } = string.Empty;
    public string TempDir { get; init; } = string.Empty;
    public string DefaultOutputDir { get; init; } = string.Empty;
    public string BackendVersion { get; set; } = string.Empty;

    public bool HasBackendExe => !string.IsNullOrWhiteSpace(NscbExePath) && System.IO.File.Exists(NscbExePath);
    public bool HasKeysFile => !string.IsNullOrWhiteSpace(KeysPath) && System.IO.File.Exists(KeysPath);
    public bool IsReady => HasBackendExe && HasKeysFile;

    public string StatusText =>
        IsReady
            ? "nscb_rust Backend"
            : !HasBackendExe
                ? "nscb_rust no encontrado"
                : "prod.keys no encontrado";

    public string DiagnosticTooltip =>
        $"Motor: {(HasBackendExe ? NscbExePath : "NO ENCONTRADO")}\n" +
        $"Versión: {(string.IsNullOrWhiteSpace(BackendVersion) ? "Desconocida" : BackendVersion)}\n" +
        $"Claves: {(HasKeysFile ? KeysPath : "NO ENCONTRADO")}\n" +
        $"Temp: {TempDir}";
}

public sealed class ConversionProgressUpdate
{
    public int CurrentGameIndex { get; init; }
    public int TotalGames { get; init; }
    public string CurrentGameTitle { get; init; } = string.Empty;
    public string PhaseMessage { get; init; } = string.Empty;
    public double OverallPercent { get; init; }
    public double CurrentItemPercent { get; init; }
}

public sealed class BatchConversionSummary
{
    public int TotalAttempted { get; init; }
    public int Succeeded { get; init; }
    public int Failed { get; init; }
    public int Skipped { get; init; }
    public int Cancelled { get; init; }
    public bool WasCancelled { get; init; }
    public TimeSpan Elapsed { get; init; }
}
