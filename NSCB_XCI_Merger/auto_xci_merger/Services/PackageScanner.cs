using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Text;
using System.Text.RegularExpressions;
using AutoXciMerger.Models;

namespace AutoXciMerger.Services;

public static partial class PackageScanner
{
    public static readonly HashSet<string> SupportedExtensions = new(StringComparer.OrdinalIgnoreCase)
    {
        ".xci", ".nsp", ".nsz", ".xcz"
    };

    [GeneratedRegex(@"^CONTENT ID:\s*([0-9a-fA-F]{16})\s*$", RegexOptions.IgnoreCase)]
    private static partial Regex ContentIdRegex();

    [GeneratedRegex(@"^-\s*Name:\s*(.+)$", RegexOptions.IgnoreCase)]
    private static partial Regex NameRegex();

    [GeneratedRegex(@"^-\s*Editor:\s*(.+)$", RegexOptions.IgnoreCase)]
    private static partial Regex EditorRegex();

    [GeneratedRegex(@"^-\s*Display Version:\s*(.+)$", RegexOptions.IgnoreCase)]
    private static partial Regex DisplayVersionRegex();

    [GeneratedRegex(@"^-\s*Content type:\s*(.+)$", RegexOptions.IgnoreCase)]
    private static partial Regex ContentTypeRegex();

    [GeneratedRegex(@"^-\s*Version:\s*(\d+)", RegexOptions.IgnoreCase)]
    private static partial Regex VersionNumericRegex();

    [GeneratedRegex(@"^-\s*DLC number:\s*(\d+)", RegexOptions.IgnoreCase)]
    private static partial Regex DlcNumberRegex();

    [GeneratedRegex(@"^-\s*DLC version Number:\s*(\d+)", RegexOptions.IgnoreCase)]
    private static partial Regex DlcVersionNumericRegex();

    [GeneratedRegex(@"(?:FULL CONTENT )?TOTAL SIZE:\s*([0-9]+(?:[.,][0-9]+)?)\s*(B|KB|KiB|MB|MiB|GB|GiB|TB|TiB)\b", RegexOptions.IgnoreCase)]
    private static partial Regex TotalSizeRegex();

    public static InputExpansionResult ExpandInputs(IEnumerable<string> rawPaths)
    {
        var files = new List<string>();
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        var ignored = new List<string>();
        int folders = 0;
        int directFiles = 0;

        foreach (var raw in rawPaths)
        {
            if (string.IsNullOrWhiteSpace(raw)) continue;
            var clean = raw.Trim().Trim('"');

            try
            {
                if (Directory.Exists(clean))
                {
                    folders++;
                    foreach (var file in EnumerateSwitchFilesSafe(clean))
                    {
                        var full = Path.GetFullPath(file);
                        if (seen.Add(full))
                            files.Add(full);
                    }
                }
                else if (File.Exists(clean))
                {
                    var ext = Path.GetExtension(clean);
                    if (SupportedExtensions.Contains(ext))
                    {
                        directFiles++;
                        var full = Path.GetFullPath(clean);
                        if (seen.Add(full))
                            files.Add(full);
                    }
                    else
                    {
                        ignored.Add(Path.GetFileName(clean));
                    }
                }
            }
            catch
            {
                ignored.Add(clean);
            }
        }

        return new InputExpansionResult
        {
            FilePaths = files,
            FoldersAdded = folders,
            DirectFilesAdded = directFiles,
            IgnoredItems = ignored
        };
    }

    private static IEnumerable<string> EnumerateSwitchFilesSafe(string rootDir)
    {
        var pending = new Stack<string>();
        pending.Push(rootDir);

        while (pending.Count > 0)
        {
            var dir = pending.Pop();

            string[] subFiles;
            try
            {
                subFiles = Directory.GetFiles(dir);
            }
            catch
            {
                continue;
            }

            foreach (var file in subFiles)
            {
                var name = Path.GetFileName(file);
                if (name.StartsWith("._", StringComparison.Ordinal))
                    continue;

                if (SupportedExtensions.Contains(Path.GetExtension(file)))
                    yield return file;
            }

            string[] subDirs;
            try
            {
                subDirs = Directory.GetDirectories(dir);
            }
            catch
            {
                continue;
            }

            foreach (var sub in subDirs)
                pending.Push(sub);
        }
    }

    public static async Task<SwitchPackageInfo> InspectFileAsync(
        string filePath,
        BackendEnvironment backend,
        CancellationToken ct = default)
    {
        var ext = Path.GetExtension(filePath).TrimStart('.').ToUpperInvariant();
        long fileSize = 0;
        try
        {
            fileSize = new FileInfo(filePath).Length;
        }
        catch
        {
            // handled below if missing
        }

        if (!File.Exists(filePath))
        {
            return new SwitchPackageInfo
            {
                IsValid = false,
                FilePath = filePath,
                Format = ext,
                FileSizeBytes = 0,
                ErrorMessage = "El archivo no existe o fue movido."
            };
        }

        if (!backend.HasBackendExe)
        {
            return new SwitchPackageInfo
            {
                IsValid = false,
                FilePath = filePath,
                Format = ext,
                FileSizeBytes = fileSize,
                ErrorMessage = $"No se encontró nscb_rust.exe en {backend.NscbExePath}."
            };
        }

        if (!backend.HasKeysFile)
        {
            return new SwitchPackageInfo
            {
                IsValid = false,
                FilePath = filePath,
                Format = ext,
                FileSizeBytes = fileSize,
                ErrorMessage = $"No se encontró prod.keys en {backend.KeysPath}."
            };
        }

        try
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
            psi.ArgumentList.Add("--ADVfilelist");
            psi.ArgumentList.Add(filePath);
            psi.ArgumentList.Add("--keys");
            psi.ArgumentList.Add(backend.KeysPath);

            using var process = Process.Start(psi);
            if (process == null)
            {
                return new SwitchPackageInfo
                {
                    IsValid = false,
                    FilePath = filePath,
                    Format = ext,
                    FileSizeBytes = fileSize,
                    ErrorMessage = "No se pudo iniciar el proceso nscb_rust.exe."
                };
            }

            var stdoutTask = process.StandardOutput.ReadToEndAsync(ct);
            var stderrTask = process.StandardError.ReadToEndAsync(ct);

            await process.WaitForExitAsync(ct);
            var stdout = await stdoutTask;
            var stderr = await stderrTask;

            if (process.ExitCode != 0)
            {
                var err = string.IsNullOrWhiteSpace(stderr) ? stdout : stderr;
                err = CleanErrorText(err);
                return new SwitchPackageInfo
                {
                    IsValid = false,
                    FilePath = filePath,
                    Format = ext,
                    FileSizeBytes = fileSize,
                    ErrorMessage = string.IsNullOrWhiteSpace(err)
                        ? $"Error al inspeccionar el archivo (código {process.ExitCode})."
                        : err
                };
            }

            return ParseAdvFileListOutput(filePath, ext, fileSize, stdout);
        }
        catch (OperationCanceledException)
        {
            throw;
        }
        catch (Exception ex)
        {
            return new SwitchPackageInfo
            {
                IsValid = false,
                FilePath = filePath,
                Format = ext,
                FileSizeBytes = fileSize,
                ErrorMessage = $"Excepción inspeccionando el archivo: {ex.Message}"
            };
        }
    }

    public static SwitchPackageInfo ParseAdvFileListOutput(
        string filePath,
        string format,
        long fileSizeBytes,
        string rawOutput)
    {
        var entries = new List<ContentEntry>();
        long? fullTotalBytes = null;

        string? currentTid = null;
        string? currentName = null;
        string? currentEditor = null;
        string? currentDisplayVer = null;
        string? currentContentType = null;
        uint currentVerNumeric = 0;
        int? currentDlcNum = null;
        long? currentSectionSize = null;

        void FlushEntry()
        {
            if (string.IsNullOrWhiteSpace(currentTid))
                return;

            var (role, baseTid) = ClassifyContentId(currentTid, currentContentType);
            entries.Add(new ContentEntry
            {
                ContentId = currentTid,
                BaseTitleId = baseTid,
                Role = role,
                Name = currentName,
                Editor = currentEditor,
                DisplayVersion = currentDisplayVer,
                ContentTypeRaw = currentContentType,
                VersionNumeric = currentVerNumeric,
                DlcNumber = currentDlcNum,
                UncompressedSizeBytes = currentSectionSize
            });
        }

        using var reader = new StringReader(rawOutput);
        string? rawLine;
        while ((rawLine = reader.ReadLine()) != null)
        {
            var line = rawLine.Trim();
            if (string.IsNullOrEmpty(line)) continue;

            var mCid = ContentIdRegex().Match(line);
            if (mCid.Success)
            {
                FlushEntry();
                currentTid = mCid.Groups[1].Value.ToUpperInvariant();
                currentName = null;
                currentEditor = null;
                currentDisplayVer = null;
                currentContentType = null;
                currentVerNumeric = 0;
                currentDlcNum = null;
                currentSectionSize = null;
                continue;
            }

            var mSize = TotalSizeRegex().Match(line);
            if (mSize.Success)
            {
                var parsedBytes = ParseHumanSizeToBytes(mSize.Groups[1].Value, mSize.Groups[2].Value);
                if (line.Contains("FULL CONTENT", StringComparison.OrdinalIgnoreCase))
                {
                    fullTotalBytes = parsedBytes;
                }
                else
                {
                    currentSectionSize = parsedBytes;
                }
                continue;
            }

            if (currentTid == null) continue;

            var mName = NameRegex().Match(line);
            if (mName.Success && currentName == null)
            {
                var val = mName.Groups[1].Value.Trim();
                if (!val.Equals("UNKNOWN", StringComparison.OrdinalIgnoreCase) && val != "-")
                    currentName = val;
                continue;
            }

            var mEditor = EditorRegex().Match(line);
            if (mEditor.Success && currentEditor == null)
            {
                currentEditor = mEditor.Groups[1].Value.Trim();
                continue;
            }

            var mDisp = DisplayVersionRegex().Match(line);
            if (mDisp.Success && currentDisplayVer == null)
            {
                var val = mDisp.Groups[1].Value.Trim();
                if (!val.Equals("UNKNOWN", StringComparison.OrdinalIgnoreCase) && val != "-")
                    currentDisplayVer = val;
                continue;
            }

            var mType = ContentTypeRegex().Match(line);
            if (mType.Success && currentContentType == null)
            {
                currentContentType = mType.Groups[1].Value.Trim();
                continue;
            }

            var mVer = VersionNumericRegex().Match(line);
            if (mVer.Success && uint.TryParse(mVer.Groups[1].Value, out var vNum))
            {
                currentVerNumeric = vNum;
                continue;
            }

            var mDlcNum = DlcNumberRegex().Match(line);
            if (mDlcNum.Success && int.TryParse(mDlcNum.Groups[1].Value, out var dlcIdx))
            {
                currentDlcNum = dlcIdx;
                continue;
            }

            var mDlcVer = DlcVersionNumericRegex().Match(line);
            if (mDlcVer.Success && uint.TryParse(mDlcVer.Groups[1].Value, out var dlcVerNum))
            {
                currentVerNumeric = dlcVerNum;
            }
        }

        FlushEntry();

        if (entries.Count == 0)
        {
            return new SwitchPackageInfo
            {
                IsValid = false,
                FilePath = filePath,
                Format = format,
                FileSizeBytes = fileSizeBytes,
                ErrorMessage = "No se detectó ningún CONTENT ID válido en el archivo (archivo corrupto o faltan claves en prod.keys)."
            };
        }

        // Compute total uncompressed size from reported sections if FULL CONTENT TOTAL SIZE wasn't printed
        if (!fullTotalBytes.HasValue)
        {
            var sectionSum = entries.Where(e => e.UncompressedSizeBytes.HasValue)
                                    .Sum(e => e.UncompressedSizeBytes!.Value);
            if (sectionSum > 0)
                fullTotalBytes = sectionSum;
        }

        var distinctBaseIds = entries
            .Select(e => e.BaseTitleId)
            .Distinct(StringComparer.OrdinalIgnoreCase)
            .ToList();

        // Prefer the BaseTitleId of a Base entry if present
        var primaryBaseId = entries.FirstOrDefault(e => e.Role == ContentRole.Base)?.BaseTitleId
                            ?? distinctBaseIds[0];

        return new SwitchPackageInfo
        {
            IsValid = true,
            FilePath = filePath,
            Format = format,
            FileSizeBytes = fileSizeBytes,
            ReportedUncompressedBytes = fullTotalBytes,
            PrimaryBaseTitleId = primaryBaseId,
            AllBaseTitleIds = distinctBaseIds,
            Entries = entries
        };
    }

    public static (ContentRole Role, string BaseTitleId) ClassifyContentId(string hexTid, string? contentTypeRaw)
    {
        var tid = ulong.Parse(hexTid, NumberStyles.HexNumber, CultureInfo.InvariantCulture);
        var low12 = tid & 0xFFFUL;

        // First check explicit Content Type reported by CNMT when available
        if (!string.IsNullOrWhiteSpace(contentTypeRaw))
        {
            if (contentTypeRaw.Contains("DLC", StringComparison.OrdinalIgnoreCase) ||
                contentTypeRaw.Contains("AddOn", StringComparison.OrdinalIgnoreCase))
            {
                var baseNum = tid & ~0x1FFFUL;
                return (ContentRole.Dlc, baseNum.ToString("X16", CultureInfo.InvariantCulture));
            }

            if (contentTypeRaw.Contains("Update", StringComparison.OrdinalIgnoreCase) ||
                contentTypeRaw.Contains("Patch", StringComparison.OrdinalIgnoreCase))
            {
                var baseNum = tid & ~0xFFFUL;
                return (ContentRole.Update, baseNum.ToString("X16", CultureInfo.InvariantCulture));
            }

            if (contentTypeRaw.Contains("Game", StringComparison.OrdinalIgnoreCase) ||
                contentTypeRaw.Contains("Application", StringComparison.OrdinalIgnoreCase))
            {
                return (ContentRole.Base, tid.ToString("X16", CultureInfo.InvariantCulture));
            }
        }

        // Standard Nintendo Switch Title ID bitmask rules:
        // ...000 => Base Game
        // ...800 => Update (Base + 0x800)
        // else   => DLC (Base + 0x1000 + index, clear low 13 bits 0x1FFF)
        if (low12 == 0x000UL)
            return (ContentRole.Base, tid.ToString("X16", CultureInfo.InvariantCulture));

        if (low12 == 0x800UL)
            return (ContentRole.Update, (tid - 0x800UL).ToString("X16", CultureInfo.InvariantCulture));

        return (ContentRole.Dlc, (tid & ~0x1FFFUL).ToString("X16", CultureInfo.InvariantCulture));
    }

    private static long? ParseHumanSizeToBytes(string numberStr, string unit)
    {
        var normalized = numberStr.Replace(',', '.');
        if (!double.TryParse(normalized, NumberStyles.Float, CultureInfo.InvariantCulture, out var val))
            return null;

        double mult = unit.ToUpperInvariant() switch
        {
            "B" => 1.0,
            "KB" or "KIB" => 1024.0,
            "MB" or "MIB" => 1024.0 * 1024.0,
            "GB" or "GIB" => 1024.0 * 1024.0 * 1024.0,
            "TB" or "TIB" => 1024.0 * 1024.0 * 1024.0 * 1024.0,
            _ => 1.0
        };

        return (long)Math.Round(val * mult);
    }

    private static string CleanErrorText(string raw)
    {
        if (string.IsNullOrWhiteSpace(raw)) return string.Empty;
        var lines = raw.Split(new[] { '\r', '\n' }, StringSplitOptions.RemoveEmptyEntries)
                       .Select(l => l.Trim())
                       .Where(l => !string.IsNullOrWhiteSpace(l))
                       .Take(3);
        return string.Join(" | ", lines);
    }
}
