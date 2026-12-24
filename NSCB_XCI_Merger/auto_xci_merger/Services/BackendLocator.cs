using System.Diagnostics;
using System.IO;
using AutoXciMerger.Models;

namespace AutoXciMerger.Services;

public static class BackendLocator
{
    public static BackendEnvironment Locate()
    {
        var candidateRoots = BuildCandidateDirectories();

        string? resolvedRoot = null;
        string? resolvedExe = null;

        foreach (var dir in candidateRoots)
        {
            var exe = Path.Combine(dir, "nscb_rust.exe");
            if (File.Exists(exe))
            {
                resolvedRoot = dir;
                resolvedExe = exe;
                break;
            }
        }

        // Fallback to AppContext.BaseDirectory if exe wasn't found
        resolvedRoot ??= NormalizeDir(AppContext.BaseDirectory);
        resolvedExe ??= Path.Combine(resolvedRoot, "nscb_rust.exe");

        var keysPath = FindKeysFile(resolvedRoot, candidateRoots);
        var tempDir = Path.Combine(resolvedRoot, "temp");
        var defaultOutDir = Path.Combine(resolvedRoot, "salida_xci");

        return new BackendEnvironment
        {
            ProjectRoot = resolvedRoot,
            NscbExePath = resolvedExe,
            KeysPath = keysPath,
            TempDir = tempDir,
            DefaultOutputDir = defaultOutDir
        };
    }

    public static async Task<string> ProbeVersionAsync(BackendEnvironment env)
    {
        if (!env.HasBackendExe)
            return string.Empty;

        try
        {
            var psi = new ProcessStartInfo
            {
                FileName = env.NscbExePath,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
                UseShellExecute = false,
                CreateNoWindow = true
            };
            psi.ArgumentList.Add("--version");

            using var proc = Process.Start(psi);
            if (proc == null) return string.Empty;

            var output = await proc.StandardOutput.ReadToEndAsync();
            await proc.WaitForExitAsync();

            var firstLine = output.Split(new[] { '\r', '\n' }, StringSplitOptions.RemoveEmptyEntries)
                                  .FirstOrDefault()?.Trim() ?? string.Empty;
            env.BackendVersion = firstLine;
            return firstLine;
        }
        catch
        {
            return string.Empty;
        }
    }

    private static List<string> BuildCandidateDirectories()
    {
        var candidates = new List<string>();
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        void AddWithAncestors(string? startDir)
        {
            if (string.IsNullOrWhiteSpace(startDir)) return;
            var current = NormalizeDir(startDir);
            for (var depth = 0; depth < 6 && !string.IsNullOrWhiteSpace(current); depth++)
            {
                if (seen.Add(current))
                    candidates.Add(current);

                var nested = Path.Combine(current, "NSCB_XCI_Merger");
                if (Directory.Exists(nested) && seen.Add(nested))
                    candidates.Add(nested);

                var parent = Directory.GetParent(current)?.FullName;
                if (string.Equals(parent, current, StringComparison.OrdinalIgnoreCase))
                    break;
                current = parent;
            }
        }

        // Order of priority: actual executable location, AppContext base dir, current working directory
        var procPath = Environment.ProcessPath;
        if (!string.IsNullOrWhiteSpace(procPath))
            AddWithAncestors(Path.GetDirectoryName(procPath));

        AddWithAncestors(AppContext.BaseDirectory);
        AddWithAncestors(Directory.GetCurrentDirectory());

        return candidates;
    }

    private static string FindKeysFile(string projectRoot, List<string> candidateRoots)
    {
        var keyCandidates = new List<string>
        {
            Path.Combine(projectRoot, "keys", "prod.keys"),
            Path.Combine(projectRoot, "prod.keys")
        };

        foreach (var dir in candidateRoots)
        {
            keyCandidates.Add(Path.Combine(dir, "keys", "prod.keys"));
            keyCandidates.Add(Path.Combine(dir, "prod.keys"));
        }

        // Secondary fallback locations used by NSCB Desktop / Switch tools
        keyCandidates.Add(Path.Combine(Path.GetTempPath(), "nscb-desktop-tools", "prod.keys"));
        keyCandidates.Add(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), ".switch", "prod.keys"));

        foreach (var path in keyCandidates.Distinct(StringComparer.OrdinalIgnoreCase))
        {
            if (File.Exists(path))
                return path;
        }

        return Path.Combine(projectRoot, "keys", "prod.keys");
    }

    private static string NormalizeDir(string path) =>
        Path.GetFullPath(path).TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar);
}
