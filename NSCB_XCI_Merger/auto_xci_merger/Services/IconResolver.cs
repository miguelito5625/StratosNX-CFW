using System.Collections.Concurrent;
using System.IO;
using System.Net.Http;
using System.Text.Json;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace AutoXciMerger.Services;

public sealed record NutdbTitleMeta(string? Name, string? IconUrl);

public sealed class IconResolver
{
    private static readonly HttpClient Http = new()
    {
        Timeout = TimeSpan.FromSeconds(10)
    };

    static IconResolver()
    {
        Http.DefaultRequestHeaders.UserAgent.ParseAdd("AutoXciMerger/1.0");
    }

    private readonly string _iconCacheDir;
    private readonly string _nutdbRawPath;
    private readonly ConcurrentDictionary<string, NutdbTitleMeta> _index = new(StringComparer.OrdinalIgnoreCase);
    private readonly ConcurrentDictionary<string, ImageSource?> _memoryIcons = new(StringComparer.OrdinalIgnoreCase);
    private volatile bool _indexLoaded;
    private readonly SemaphoreSlim _indexLock = new(1, 1);

    public IconResolver()
    {
        var localAppData = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        _nutdbRawPath = Path.Combine(localAppData, "nscb", "nutdb", "nutdb.raw.json");
        _iconCacheDir = Path.Combine(localAppData, "nscb", "icon_cache");
    }

    public async Task EnsureIndexLoadedAsync(CancellationToken ct = default)
    {
        if (_indexLoaded) return;

        await _indexLock.WaitAsync(ct);
        try
        {
            if (_indexLoaded) return;
            if (!File.Exists(_nutdbRawPath))
            {
                _indexLoaded = true;
                return;
            }

            await Task.Run(() =>
            {
                try
                {
                    using var stream = File.OpenRead(_nutdbRawPath);
                    using var doc = JsonDocument.Parse(stream);
                    if (doc.RootElement.ValueKind != JsonValueKind.Object)
                        return;

                    foreach (var prop in doc.RootElement.EnumerateObject())
                    {
                        if (prop.Value.ValueKind != JsonValueKind.Object) continue;

                        if (!prop.Value.TryGetProperty("id", out var idEl) || idEl.ValueKind != JsonValueKind.String)
                            continue;

                        var id = idEl.GetString();
                        if (string.IsNullOrWhiteSpace(id) || id.Length != 16) continue;

                        string? name = null;
                        if (prop.Value.TryGetProperty("name", out var nameEl) && nameEl.ValueKind == JsonValueKind.String)
                            name = nameEl.GetString();

                        string? iconUrl = null;
                        if (prop.Value.TryGetProperty("iconUrl", out var iconEl) && iconEl.ValueKind == JsonValueKind.String)
                            iconUrl = iconEl.GetString();

                        if (!string.IsNullOrWhiteSpace(name) || !string.IsNullOrWhiteSpace(iconUrl))
                        {
                            _index[id.ToUpperInvariant()] = new NutdbTitleMeta(name, iconUrl);
                        }
                    }
                }
                catch
                {
                    // Non-fatal: icons/names are best-effort enrichment
                }
            }, ct);

            _indexLoaded = true;
        }
        finally
        {
            _indexLock.Release();
        }
    }

    public NutdbTitleMeta? TryGetMetadata(string baseTitleId)
    {
        if (string.IsNullOrWhiteSpace(baseTitleId)) return null;
        return _index.TryGetValue(baseTitleId.ToUpperInvariant(), out var meta) ? meta : null;
    }

    public async Task<ImageSource?> ResolveIconAsync(string baseTitleId, CancellationToken ct = default)
    {
        if (string.IsNullOrWhiteSpace(baseTitleId)) return null;
        var key = baseTitleId.ToUpperInvariant();

        if (_memoryIcons.TryGetValue(key, out var cached))
            return cached;

        await EnsureIndexLoadedAsync(ct);

        Directory.CreateDirectory(_iconCacheDir);
        var localFile = Path.Combine(_iconCacheDir, $"{key}.jpg");

        // 1. Load from local disk cache if present
        if (File.Exists(localFile))
        {
            var img = LoadFrozenBitmap(localFile);
            if (img != null)
            {
                _memoryIcons[key] = img;
                return img;
            }
        }

        // 2. Download from NUTDB iconUrl if available
        if (_index.TryGetValue(key, out var meta) && !string.IsNullOrWhiteSpace(meta.IconUrl))
        {
            try
            {
                var bytes = await Http.GetByteArrayAsync(meta.IconUrl, ct);
                if (bytes.Length > 256)
                {
                    await File.WriteAllBytesAsync(localFile, bytes, ct);
                    var img = LoadFrozenBitmapFromBytes(bytes);
                    if (img != null)
                    {
                        _memoryIcons[key] = img;
                        return img;
                    }
                }
            }
            catch
            {
                // Offline or transient CDN error: fall back cleanly to monogram badge
            }
        }

        _memoryIcons[key] = null;
        return null;
    }

    private static ImageSource? LoadFrozenBitmap(string filePath)
    {
        try
        {
            var bytes = File.ReadAllBytes(filePath);
            return LoadFrozenBitmapFromBytes(bytes);
        }
        catch
        {
            return null;
        }
    }

    private static ImageSource? LoadFrozenBitmapFromBytes(byte[] bytes)
    {
        try
        {
            using var ms = new MemoryStream(bytes);
            var bmp = new BitmapImage();
            bmp.BeginInit();
            bmp.CacheOption = BitmapCacheOption.OnLoad;
            bmp.DecodePixelWidth = 112;
            bmp.StreamSource = ms;
            bmp.EndInit();
            bmp.Freeze();
            return bmp;
        }
        catch
        {
            return null;
        }
    }
}
