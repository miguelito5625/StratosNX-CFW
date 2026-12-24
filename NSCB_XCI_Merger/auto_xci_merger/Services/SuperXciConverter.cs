using System.Diagnostics;
using System.IO;
using System.Text;
using System.Text.RegularExpressions;
using AutoXciMerger.Models;

namespace AutoXciMerger.Services;

public sealed partial class SuperXciConverter
{
    private Process? _activeProcess;
    private readonly object _procLock = new();

    [GeneratedRegex(@"Output written to\s+(.+)$", RegexOptions.IgnoreCase)]
    private static partial Regex OutputWrittenRegex();

    public void ForceKillCurrentProcess()
    {
        lock (_procLock)
        {
            try
            {
                if (_activeProcess != null && !_activeProcess.HasExited)
                    _activeProcess.Kill(entireProcessTree: true);
            }
            catch
            {
                // Best effort
            }
        }
    }

    public async Task<BatchConversionSummary> ConvertBatchAsync(
        IReadOnlyList<GameGroup> allGroups,
        string outputFolder,
        BackendEnvironment backend,
        Action<string> onLog,
        Action<ConversionProgressUpdate> onProgress,
        Action<GameGroup, GameCardStatus, string, double> onGroupStatusChanged,
        CancellationToken cancelBetweenGamesToken,
        CancellationToken forceAbortToken)
    {
        var sw = Stopwatch.StartNew();

        void Log(string msg) => onLog($"[{DateTime.Now:HH:mm:ss}] {msg}");

        Directory.CreateDirectory(outputFolder);
        Directory.CreateDirectory(backend.TempDir);

        var readyGames = new List<GameGroup>();
        int skipped = 0;

        foreach (var g in allGroups)
        {
            if (g.HasBase)
            {
                readyGames.Add(g);
                onGroupStatusChanged(g, GameCardStatus.Queued, "En espera en la cola...", 0);
            }
            else
            {
                skipped++;
                onGroupStatusChanged(g, GameCardStatus.Skipped, "Omitido: falta el archivo BASE", 0);
                Log($"[OMITIDO] {g.TitleName} [{g.BaseTitleId}] — sin juego base.");
            }
        }

        Log("======================================================================");
        Log($"Iniciando conversión por lotes a Super XCI ({readyGames.Count} juego(s) válidos)");
        Log($"Motor: {backend.NscbExePath}");
        Log($"Claves: {backend.KeysPath}");
        Log($"Destino: {outputFolder}");
        Log("======================================================================");

        int succeeded = 0;
        int failed = 0;
        int cancelled = 0;
        bool wasCancelled = false;

        for (int i = 0; i < readyGames.Count; i++)
        {
            var game = readyGames[i];

            if (cancelBetweenGamesToken.IsCancellationRequested || forceAbortToken.IsCancellationRequested)
            {
                wasCancelled = true;
                for (int rem = i; rem < readyGames.Count; rem++)
                {
                    cancelled++;
                    onGroupStatusChanged(readyGames[rem], GameCardStatus.Cancelled, "Cancelado por el usuario", 0);
                }
                Log($"[CANCELADO] Cola detenida antes de procesar '{game.TitleName}'. {cancelled} juego(s) restante(s) cancelado(s).");
                break;
            }

            double basePercent = readyGames.Count > 0 ? (i * 100.0) / readyGames.Count : 0;
            double slicePercent = readyGames.Count > 0 ? 100.0 / readyGames.Count : 100.0;

            void ReportPhase(string phase, double itemPct)
            {
                itemPct = Math.Clamp(itemPct, 0, 100);
                var overall = Math.Clamp(basePercent + (slicePercent * itemPct / 100.0), 0, 100);
                onGroupStatusChanged(game, GameCardStatus.Processing, phase, itemPct);
                onProgress(new ConversionProgressUpdate
                {
                    CurrentGameIndex = i + 1,
                    TotalGames = readyGames.Count,
                    CurrentGameTitle = game.TitleName,
                    PhaseMessage = phase,
                    OverallPercent = overall,
                    CurrentItemPercent = itemPct
                });
            }

            Log($"--- [{i + 1}/{readyGames.Count}] {game.TitleName} [{game.BaseTitleId}] ---");
            foreach (var inputPath in game.OrderedMergeInputPaths)
            {
                Log($"  Entrada: {Path.GetFileName(inputPath)} ({Path.GetExtension(inputPath).TrimStart('.').ToUpperInvariant()})");
            }
            if (game.SupersededUpdates.Count > 0)
            {
                Log($"  Nota: {game.SupersededUpdates.Count} update(s) antiguo(s) omitido(s) automáticamente.");
            }

            ReportPhase("Verificando archivos y espacio en disco...", 2);

            var preCheckError = ValidateGamePreconditions(game, outputFolder, backend, out var chosenTempRoot);
            if (preCheckError != null)
            {
                failed++;
                onGroupStatusChanged(game, GameCardStatus.Failed, preCheckError, 0);
                Log($"[ERROR] {game.TitleName}: {preCheckError}");
                continue;
            }

            var jobId = Guid.NewGuid().ToString("N")[..10];
            // Stage directly inside a temporary subfolder in the destination directory
            // so the final move to <OutputFileName> is an instant atomic rename on the same drive.
            var stageDir = Path.Combine(outputFolder, $"._xci_stage_{jobId}");
            var tempWorkDir = Path.Combine(chosenTempRoot, $"work_{jobId}");

            try
            {
                Directory.CreateDirectory(stageDir);
                Directory.CreateDirectory(tempWorkDir);

                var inputs = game.OrderedMergeInputPaths;
                var hasCompressed = game.AllScannedFiles.Any(f =>
                    inputs.Contains(f.FilePath, StringComparer.OrdinalIgnoreCase) && f.IsCompressed);

                ReportPhase(
                    hasCompressed
                        ? "Descomprimiendo NSZ/XCZ y recolectando NCAs..."
                        : "Recolectando NCAs y preparando empaquetado XCI...",
                    8);

                var (exitCode, reportedOutputPath, errorHint) = await RunNscbMergeAsync(
                    backend,
                    inputs,
                    stageDir,
                    tempWorkDir,
                    game.EstimatedOutputBytes,
                    hasCompressed,
                    Log,
                    ReportPhase,
                    forceAbortToken);

                if (forceAbortToken.IsCancellationRequested)
                {
                    wasCancelled = true;
                    cancelled++;
                    onGroupStatusChanged(game, GameCardStatus.Cancelled, "Proceso detenido por el usuario", 0);
                    Log($"[CANCELADO] Proceso interrumpido durante '{game.TitleName}'.");
                    for (int rem = i + 1; rem < readyGames.Count; rem++)
                    {
                        cancelled++;
                        onGroupStatusChanged(readyGames[rem], GameCardStatus.Cancelled, "Cancelado por el usuario", 0);
                    }
                    break;
                }

                if (exitCode != 0)
                {
                    failed++;
                    var reason = string.IsNullOrWhiteSpace(errorHint)
                        ? $"nscb_rust finalizó con código {exitCode}. Revisa los logs para más detalles."
                        : errorHint;
                    onGroupStatusChanged(game, GameCardStatus.Failed, reason, 0);
                    Log($"[ERROR] Falló la generación de Super XCI para {game.TitleName}: {reason}");
                    continue;
                }

                ReportPhase("Finalizando y renombrando archivo Super XCI...", 96);

                var producedXci = ResolveProducedXci(reportedOutputPath, stageDir);
                if (producedXci == null || !File.Exists(producedXci))
                {
                    failed++;
                    const string noFileErr = "El backend terminó sin error pero no se encontró ningún archivo .xci generado.";
                    onGroupStatusChanged(game, GameCardStatus.Failed, noFileErr, 0);
                    Log($"[ERROR] {noFileErr}");
                    continue;
                }

                var finalPath = ResolveSafeFinalOutputPath(outputFolder, game.OutputFileName, inputs);
                File.Move(producedXci, finalPath, overwrite: true);

                var finalBytes = new FileInfo(finalPath).Length;
                game.OutputFilePath = finalPath;
                succeeded++;

                onGroupStatusChanged(
                    game,
                    GameCardStatus.Completed,
                    $"Super XCI generado ({GameGroup.FormatBytes(finalBytes)})",
                    100);

                onProgress(new ConversionProgressUpdate
                {
                    CurrentGameIndex = i + 1,
                    TotalGames = readyGames.Count,
                    CurrentGameTitle = game.TitleName,
                    PhaseMessage = $"Completado: {Path.GetFileName(finalPath)}",
                    OverallPercent = Math.Clamp(basePercent + slicePercent, 0, 100),
                    CurrentItemPercent = 100
                });

                Log($"[OK] Generado: {finalPath} ({GameGroup.FormatBytes(finalBytes)})");
            }
            catch (OperationCanceledException)
            {
                wasCancelled = true;
                cancelled++;
                onGroupStatusChanged(game, GameCardStatus.Cancelled, "Proceso detenido por el usuario", 0);
                Log($"[CANCELADO] Conversión abortada en '{game.TitleName}'.");
                for (int rem = i + 1; rem < readyGames.Count; rem++)
                {
                    cancelled++;
                    onGroupStatusChanged(readyGames[rem], GameCardStatus.Cancelled, "Cancelado por el usuario", 0);
                }
                break;
            }
            catch (Exception ex)
            {
                failed++;
                var diag = ClassifyException(ex);
                onGroupStatusChanged(game, GameCardStatus.Failed, diag, 0);
                Log($"[ERROR] Excepción procesando {game.TitleName}: {ex.Message}");
            }
            finally
            {
                SafeDeleteDirectory(stageDir);
                SafeDeleteDirectory(tempWorkDir);
            }
        }

        sw.Stop();
        Log("======================================================================");
        Log($"Resumen final: {succeeded} Super XCI generados | {failed} error(es) | {skipped} omitido(s) | {cancelled} cancelado(s) | Tiempo: {sw.Elapsed:hh\\:mm\\:ss}");
        Log("======================================================================");

        return new BatchConversionSummary
        {
            TotalAttempted = readyGames.Count,
            Succeeded = succeeded,
            Failed = failed,
            Skipped = skipped,
            Cancelled = cancelled,
            WasCancelled = wasCancelled,
            Elapsed = sw.Elapsed
        };
    }

    private static string? ValidateGamePreconditions(
        GameGroup game,
        string outputFolder,
        BackendEnvironment backend,
        out string chosenTempRoot)
    {
        chosenTempRoot = backend.TempDir;

        if (!backend.HasBackendExe)
            return $"Falta el motor nscb_rust.exe en {backend.NscbExePath}.";

        if (!backend.HasKeysFile)
            return $"Falta prod.keys en {backend.KeysPath}.";

        var inputs = game.OrderedMergeInputPaths;
        if (inputs.Count == 0)
            return "No hay archivos de entrada asignados para este juego.";

        foreach (var path in inputs)
        {
            if (!File.Exists(path))
                return $"Archivo no encontrado: {Path.GetFileName(path)}.";
        }

        // Check destination drive free space
        long neededOutputBytes = (long)(game.EstimatedOutputBytes * 1.05) + (128L * 1024 * 1024);
        var outRoot = Path.GetPathRoot(Path.GetFullPath(outputFolder));
        long outDriveFree = GetFreeDiskSpaceSafe(outRoot);

        // Check temp space if compressed inputs (.nsz/.xcz) require decompression
        var compressedInputs = game.AllScannedFiles
            .Where(f => inputs.Contains(f.FilePath, StringComparer.OrdinalIgnoreCase) && f.IsCompressed)
            .ToList();

        long neededTempBytes = 0;
        foreach (var c in compressedInputs)
        {
            neededTempBytes += c.ReportedUncompressedBytes.HasValue && c.ReportedUncompressedBytes.Value > 0
                ? c.ReportedUncompressedBytes.Value
                : (long)(c.FileSizeBytes * 2.2);
        }
        if (neededTempBytes > 0)
            neededTempBytes += 256L * 1024 * 1024;

        var defaultTempRoot = Path.GetPathRoot(Path.GetFullPath(backend.TempDir));
        long tempDriveFree = GetFreeDiskSpaceSafe(defaultTempRoot);

        // If temp drive doesn't have enough space for NSZ/XCZ decompression but output drive does,
        // automatically place temporary decompression work folder on output drive.
        if (neededTempBytes > 0 && tempDriveFree >= 0 && tempDriveFree < neededTempBytes)
        {
            if (outDriveFree >= neededOutputBytes + neededTempBytes)
            {
                chosenTempRoot = Path.Combine(outputFolder, "._xci_temp");
                defaultTempRoot = outRoot;
                tempDriveFree = outDriveFree;
            }
        }

        bool sameDrive = string.Equals(outRoot, defaultTempRoot, StringComparison.OrdinalIgnoreCase);

        if (sameDrive && outDriveFree >= 0)
        {
            long combinedNeeded = neededOutputBytes + neededTempBytes;
            if (outDriveFree < combinedNeeded)
            {
                return $"Espacio insuficiente en {outRoot}: disponibles {GameGroup.FormatBytes(outDriveFree)}, necesarios aprox. {GameGroup.FormatBytes(combinedNeeded)}.";
            }
        }
        else
        {
            if (outDriveFree >= 0 && outDriveFree < neededOutputBytes)
            {
                return $"Espacio insuficiente en destino ({outRoot}): disponibles {GameGroup.FormatBytes(outDriveFree)}, necesarios aprox. {GameGroup.FormatBytes(neededOutputBytes)}.";
            }

            if (neededTempBytes > 0 && tempDriveFree >= 0 && tempDriveFree < neededTempBytes)
            {
                return $"Espacio insuficiente en disco temporal ({defaultTempRoot}) para descomprimir NSZ/XCZ: disponibles {GameGroup.FormatBytes(tempDriveFree)}, necesarios aprox. {GameGroup.FormatBytes(neededTempBytes)}.";
            }
        }

        return null;
    }

    private async Task<(int ExitCode, string? OutputPath, string? ErrorHint)> RunNscbMergeAsync(
        BackendEnvironment backend,
        IReadOnlyList<string> inputFiles,
        string stageDir,
        string tempWorkDir,
        long estimatedOutputBytes,
        bool hasCompressedInputs,
        Action<string> log,
        Action<string, double> reportPhase,
        CancellationToken forceAbortToken)
    {
        var psi = new ProcessStartInfo
        {
            FileName = backend.NscbExePath,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            StandardOutputEncoding = Encoding.UTF8,
            StandardErrorEncoding = Encoding.UTF8,
            UseShellExecute = false,
            CreateNoWindow = true,
            WorkingDirectory = backend.ProjectRoot
        };

        // Always use -d (direct_multi) + -t xci + -n (exclude deltas) + --pv
        // nscb_rust auto-decompresses .nsz/.xcz inputs into --temp-dir and outputs a clean Super XCI.
        psi.ArgumentList.Add("-d");
        foreach (var file in inputFiles)
            psi.ArgumentList.Add(file);

        psi.ArgumentList.Add("-t");
        psi.ArgumentList.Add("xci");
        psi.ArgumentList.Add("-n");
        psi.ArgumentList.Add("--pv");
        psi.ArgumentList.Add("--keys");
        psi.ArgumentList.Add(backend.KeysPath);
        psi.ArgumentList.Add("-o");
        psi.ArgumentList.Add(stageDir);
        psi.ArgumentList.Add("--temp-dir");
        psi.ArgumentList.Add(tempWorkDir);

        using var process = new Process { StartInfo = psi, EnableRaisingEvents = true };
        string? outputWrittenPath = null;
        string? detectedError = null;
        double currentPercent = 8;
        string currentPhase = hasCompressedInputs
            ? "Descomprimiendo NSZ/XCZ y recolectando NCAs..."
            : "Recolectando NCAs...";

        void HandleLine(string? line, bool isError)
        {
            if (string.IsNullOrWhiteSpace(line)) return;
            var trimmed = line.Trim();
            log(isError ? $"  [stderr] {trimmed}" : $"  {trimmed}");

            var mOut = OutputWrittenRegex().Match(trimmed);
            if (mOut.Success)
            {
                outputWrittenPath = mOut.Groups[1].Value.Trim().Trim('"');
                currentPercent = 94;
                currentPhase = "Super XCI escrito por nscb_rust...";
                reportPhase(currentPhase, currentPercent);
                return;
            }

            if (trimmed.Contains("Auto-decompressing", StringComparison.OrdinalIgnoreCase) ||
                trimmed.Contains("Decompressing", StringComparison.OrdinalIgnoreCase))
            {
                currentPercent = Math.Max(currentPercent, 22);
                currentPhase = $"Descomprimiendo: {trimmed}";
                reportPhase(currentPhase, currentPercent);
            }
            else if (trimmed.Contains("Collecting NCA files", StringComparison.OrdinalIgnoreCase))
            {
                currentPercent = Math.Max(currentPercent, 14);
                currentPhase = "Recolectando NCAs de los paquetes...";
                reportPhase(currentPhase, currentPercent);
            }
            else if (trimmed.Contains("Merging", StringComparison.OrdinalIgnoreCase) ||
                     trimmed.Contains("Building XCI", StringComparison.OrdinalIgnoreCase))
            {
                currentPercent = Math.Max(currentPercent, hasCompressedInputs ? 45 : 30);
                currentPhase = "Empaquetando Super XCI...";
                reportPhase(currentPhase, currentPercent);
            }

            var hint = DetectBackendErrorHint(trimmed);
            if (hint != null)
                detectedError = hint;
            else if (isError && detectedError == null && trimmed.Contains("Error", StringComparison.OrdinalIgnoreCase))
                detectedError = trimmed;
        }

        if (!process.Start())
            throw new InvalidOperationException("No se pudo iniciar nscb_rust.exe.");

        lock (_procLock)
        {
            _activeProcess = process;
        }

        using var abortReg = forceAbortToken.Register(ForceKillCurrentProcess);
        using var monitorCts = new CancellationTokenSource();

        // Watch growing staged .xci size to provide smooth real-time progress during multi-GB writes
        var monitorTask = Task.Run(async () =>
        {
            while (!monitorCts.IsCancellationRequested)
            {
                try
                {
                    await Task.Delay(500, monitorCts.Token);
                    var xciFiles = Directory.GetFiles(stageDir, "*.xci");
                    if (xciFiles.Length > 0 && estimatedOutputBytes > 0)
                    {
                        var written = new FileInfo(xciFiles[0]).Length;
                        if (written > 0)
                        {
                            double writeRatio = Math.Clamp((double)written / estimatedOutputBytes, 0.0, 1.0);
                            double startPct = hasCompressedInputs ? 45.0 : 25.0;
                            double mapped = startPct + writeRatio * (93.0 - startPct);
                            if (mapped > currentPercent)
                            {
                                currentPercent = mapped;
                                reportPhase(
                                    $"Escribiendo Super XCI ({GameGroup.FormatBytes(written)} / ~{GameGroup.FormatBytes(estimatedOutputBytes)})...",
                                    currentPercent);
                            }
                        }
                    }
                }
                catch (OperationCanceledException)
                {
                    break;
                }
                catch
                {
                    // Ignore transient IO while file is being created
                }
            }
        });

        try
        {
            var stdoutTask = ReadLinesAsync(process.StandardOutput, l => HandleLine(l, false));
            var stderrTask = ReadLinesAsync(process.StandardError, l => HandleLine(l, true));

            await Task.WhenAll(process.WaitForExitAsync(forceAbortToken), stdoutTask, stderrTask);
            monitorCts.Cancel();
            await monitorTask;

            return (process.ExitCode, outputWrittenPath, detectedError);
        }
        finally
        {
            monitorCts.Cancel();
            lock (_procLock)
            {
                if (ReferenceEquals(_activeProcess, process))
                    _activeProcess = null;
            }
        }
    }

    private static async Task ReadLinesAsync(StreamReader reader, Action<string?> onLine)
    {
        while (true)
        {
            var line = await reader.ReadLineAsync();
            if (line == null) break;
            onLine(line);
        }
    }

    private static string? ResolveProducedXci(string? reportedPath, string stageDir)
    {
        if (!string.IsNullOrWhiteSpace(reportedPath) && File.Exists(reportedPath))
            return reportedPath;

        if (!Directory.Exists(stageDir))
            return null;

        return Directory.GetFiles(stageDir, "*.xci", SearchOption.AllDirectories)
                        .OrderByDescending(f => new FileInfo(f).Length)
                        .FirstOrDefault();
    }

    private static string ResolveSafeFinalOutputPath(
        string outputFolder,
        string desiredFileName,
        IReadOnlyList<string> inputPaths)
    {
        var candidate = Path.Combine(outputFolder, desiredFileName);
        var fullCandidate = Path.GetFullPath(candidate);

        // Never overwrite one of the source input files if user chose the same folder as source
        bool collidesWithInput = inputPaths.Any(p =>
            Path.GetFullPath(p).Equals(fullCandidate, StringComparison.OrdinalIgnoreCase));

        if (!collidesWithInput)
            return fullCandidate;

        var stem = Path.GetFileNameWithoutExtension(desiredFileName);
        return Path.Combine(outputFolder, $"{stem} [Merged].xci");
    }

    private static string? DetectBackendErrorHint(string line)
    {
        if (line.Contains("master_key", StringComparison.OrdinalIgnoreCase) ||
            line.Contains("header_key", StringComparison.OrdinalIgnoreCase) ||
            line.Contains("key_area_key", StringComparison.OrdinalIgnoreCase) ||
            line.Contains("missing key", StringComparison.OrdinalIgnoreCase) ||
            line.Contains("prod.keys", StringComparison.OrdinalIgnoreCase))
        {
            return "Claves faltantes o desactualizadas en prod.keys para descifrar este juego/update.";
        }

        if (line.Contains("No space left", StringComparison.OrdinalIgnoreCase) ||
            line.Contains("not enough space", StringComparison.OrdinalIgnoreCase) ||
            line.Contains("disk full", StringComparison.OrdinalIgnoreCase) ||
            line.Contains("os error 112", StringComparison.OrdinalIgnoreCase))
        {
            return "Espacio insuficiente en disco durante la descompresión o escritura del Super XCI.";
        }

        if (line.Contains("Invalid magic", StringComparison.OrdinalIgnoreCase) ||
            line.Contains("corrupt", StringComparison.OrdinalIgnoreCase) ||
            line.Contains("unexpected end of file", StringComparison.OrdinalIgnoreCase) ||
            line.Contains("failed to fill whole buffer", StringComparison.OrdinalIgnoreCase))
        {
            return "Archivo de entrada dañado, incompleto o corrupto.";
        }

        return null;
    }

    private static string ClassifyException(Exception ex)
    {
        if (ex is IOException ioEx && (ioEx.HResult == unchecked((int)0x80070070) ||
            ioEx.Message.Contains("space", StringComparison.OrdinalIgnoreCase) ||
            ioEx.Message.Contains("espacio", StringComparison.OrdinalIgnoreCase)))
        {
            return "Espacio insuficiente en disco al escribir o mover el Super XCI.";
        }

        return ex.Message;
    }

    private static long GetFreeDiskSpaceSafe(string? rootPath)
    {
        try
        {
            if (string.IsNullOrWhiteSpace(rootPath)) return -1;
            var di = new DriveInfo(rootPath);
            return di.IsReady ? di.AvailableFreeSpace : -1;
        }
        catch
        {
            return -1;
        }
    }

    private static void SafeDeleteDirectory(string path)
    {
        try
        {
            if (Directory.Exists(path))
                Directory.Delete(path, recursive: true);
        }
        catch
        {
            // Non-fatal cleanup error
        }
    }
}
