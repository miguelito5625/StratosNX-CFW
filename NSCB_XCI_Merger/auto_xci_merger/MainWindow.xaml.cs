using System.Collections.ObjectModel;
using System.Diagnostics;
using System.IO;
using System.Text;
using System.Windows;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Effects;
using AutoXciMerger.Models;
using AutoXciMerger.Services;
using Microsoft.Win32;

namespace AutoXciMerger;

public partial class MainWindow : Window
{
    private BackendEnvironment _backend = new();
    private readonly IconResolver _iconResolver = new();
    private readonly SuperXciConverter _converter = new();

    private readonly Dictionary<string, SwitchPackageInfo> _scannedPackages = new(StringComparer.OrdinalIgnoreCase);
    private readonly List<SwitchPackageInfo> _failedPackages = new();
    private readonly ObservableCollection<GameGroup> _gameGroups = new();

    private readonly StringBuilder _logBuffer = new();
    private int _logLineCount;
    private bool _logsExpanded;

    private int _droppedFoldersCount;
    private int _droppedDirectFilesCount;
    private string _outputFolder = string.Empty;

    private bool _isScanning;
    private bool _isConverting;
    private bool _batchFinished;

    private CancellationTokenSource? _betweenGamesCts;
    private CancellationTokenSource? _forceAbortCts;

    public MainWindow()
    {
        InitializeComponent();
        GamesItemsControl.ItemsSource = _gameGroups;
        Loaded += MainWindow_Loaded;
        StateChanged += MainWindow_StateChanged;
    }

    private async void MainWindow_Loaded(object sender, RoutedEventArgs e)
    {
        _backend = BackendLocator.Locate();
        UpdateBackendStatusVisual();

        if (_backend.HasBackendExe)
        {
            var version = await BackendLocator.ProbeVersionAsync(_backend);
            if (!string.IsNullOrWhiteSpace(version))
            {
                BackendVersionSubLabel.Text = version;
                BackendVersionSubLabel.Visibility = Visibility.Visible;
            }
            UpdateBackendStatusVisual();
        }

        // Preload local NUTDB index in background so icons & fallback titles resolve instantly
        _ = Task.Run(() => _iconResolver.EnsureIndexLoadedAsync());

        RefreshUiState();
    }

    private void MainWindow_StateChanged(object? sender, EventArgs e)
    {
        if (WindowState == WindowState.Maximized)
        {
            RootWindowBorder.Margin = new Thickness(7);
            MaxRestoreIcon.Data = Geometry.Parse("M 0.5,2.5 L 7.5,2.5 L 7.5,9.5 L 0.5,9.5 Z M 2.5,2.5 L 2.5,0.5 L 9.5,0.5 L 9.5,7.5 L 7.5,7.5");
        }
        else
        {
            RootWindowBorder.Margin = new Thickness(0);
            MaxRestoreIcon.Data = Geometry.Parse("M 0.5,0.5 L 9.5,0.5 L 9.5,9.5 L 0.5,9.5 Z");
        }
    }

    private void UpdateBackendStatusVisual()
    {
        BackendStatusLabel.Text = _backend.StatusText;
        BackendStatusContainer.ToolTip = _backend.DiagnosticTooltip;

        if (_backend.IsReady)
        {
            var green = Color.FromRgb(16, 185, 129);
            BackendStatusDot.Fill = new SolidColorBrush(green);
            BackendStatusDot.Effect = new DropShadowEffect { Color = green, BlurRadius = 8, ShadowDepth = 0, Opacity = 0.85 };
            BackendStatusLabel.Foreground = new SolidColorBrush(Color.FromRgb(136, 150, 172));
        }
        else
        {
            var warn = _backend.HasBackendExe ? Color.FromRgb(245, 158, 11) : Color.FromRgb(239, 68, 68);
            BackendStatusDot.Fill = new SolidColorBrush(warn);
            BackendStatusDot.Effect = new DropShadowEffect { Color = warn, BlurRadius = 8, ShadowDepth = 0, Opacity = 0.85 };
            BackendStatusLabel.Foreground = new SolidColorBrush(warn);
        }
    }

    // ==================== WINDOW CHROME ACTIONS ====================

    private void Minimize_Click(object sender, RoutedEventArgs e) => WindowState = WindowState.Minimized;

    private void MaximizeRestore_Click(object sender, RoutedEventArgs e) =>
        WindowState = WindowState == WindowState.Maximized ? WindowState.Normal : WindowState.Maximized;

    private void Close_Click(object sender, RoutedEventArgs e) => Close();

    private void Window_Closing(object? sender, System.ComponentModel.CancelEventArgs e)
    {
        if (_isConverting)
        {
            var res = MessageBox.Show(
                "Hay una conversión de Super XCI en curso.\n\n¿Deseas detener el proceso actual y cerrar la aplicación?",
                "Conversión en progreso",
                MessageBoxButton.YesNo,
                MessageBoxImage.Warning);

            if (res != MessageBoxResult.Yes)
            {
                e.Cancel = true;
                return;
            }

            _betweenGamesCts?.Cancel();
            _forceAbortCts?.Cancel();
            _converter.ForceKillCurrentProcess();
        }
    }

    // ==================== DRAG & DROP + BROWSE INPUTS ====================

    private void Window_PreviewDragOver(object sender, DragEventArgs e)
    {
        if (_isConverting || _batchFinished)
        {
            e.Effects = DragDropEffects.None;
            e.Handled = true;
            return;
        }

        if (e.Data.GetDataPresent(DataFormats.FileDrop))
        {
            e.Effects = DragDropEffects.Copy;
            SetDropHoverVisual(true);
        }
        else
        {
            e.Effects = DragDropEffects.None;
        }
        e.Handled = true;
    }

    private void Window_DragLeave(object sender, DragEventArgs e) => SetDropHoverVisual(false);

    private async void Window_Drop(object sender, DragEventArgs e)
    {
        SetDropHoverVisual(false);
        if (_isConverting || _batchFinished) return;

        if (e.Data.GetData(DataFormats.FileDrop) is string[] droppedPaths && droppedPaths.Length > 0)
        {
            await IngestPathsAsync(droppedPaths);
        }
    }

    private void SetDropHoverVisual(bool active)
    {
        if (active)
        {
            EmptyDropzoneBg.Background = (Brush)FindResource("BgDropzoneHover");
            EmptyDropzoneDash.Stroke = (Brush)FindResource("AccentEmerald");
            CompactDropzoneBg.Background = new SolidColorBrush(Color.FromRgb(16, 46, 42));
            CompactDropzoneDash.Stroke = (Brush)FindResource("AccentEmerald");
        }
        else
        {
            EmptyDropzoneBg.Background = (Brush)FindResource("BgDropzone");
            EmptyDropzoneDash.Stroke = (Brush)FindResource("BorderDashedIdle");
            CompactDropzoneBg.Background = (Brush)FindResource("BgDropzoneCollapsed");
            CompactDropzoneDash.Stroke = new SolidColorBrush(Color.FromRgb(29, 110, 94));
        }
    }

    private async void BrowseFolders_Click(object sender, RoutedEventArgs e)
    {
        if (_isConverting) return;

        var dialog = new OpenFolderDialog
        {
            Title = "Selecciona una o varias carpetas con juegos de Nintendo Switch",
            Multiselect = true
        };

        if (dialog.ShowDialog(this) == true && dialog.FolderNames.Length > 0)
        {
            await IngestPathsAsync(dialog.FolderNames);
        }
    }

    private async void BrowseFiles_Click(object sender, RoutedEventArgs e)
    {
        if (_isConverting) return;

        var dialog = new OpenFileDialog
        {
            Title = "Selecciona archivos de Nintendo Switch (XCI, NSP, NSZ, XCZ)",
            Filter = "Archivos Nintendo Switch (*.xci;*.nsp;*.nsz;*.xcz)|*.xci;*.nsp;*.nsz;*.xcz|Todos los archivos (*.*)|*.*",
            Multiselect = true
        };

        if (dialog.ShowDialog(this) == true && dialog.FileNames.Length > 0)
        {
            await IngestPathsAsync(dialog.FileNames);
        }
    }

    private void CompactDropzone_Click(object sender, MouseButtonEventArgs e)
    {
        if (!_isConverting && !_isScanning)
            BrowseFolders_Click(sender, new RoutedEventArgs());
    }

    private async Task IngestPathsAsync(IEnumerable<string> rawPaths)
    {
        // Re-check backend paths in case user copied prod.keys after opening the app
        _backend = BackendLocator.Locate();
        UpdateBackendStatusVisual();

        if (!_backend.IsReady)
        {
            var missing = !_backend.HasBackendExe
                ? $"No se encontró el motor nscb_rust.exe.\nRuta esperada: {_backend.NscbExePath}"
                : $"No se encontró el archivo prod.keys.\nColoca tus claves en: {_backend.KeysPath}";

            MessageBox.Show(missing, "Backend incompleto", MessageBoxButton.OK, MessageBoxImage.Error);
            return;
        }

        var expansion = await Task.Run(() => PackageScanner.ExpandInputs(rawPaths));
        var newFiles = expansion.FilePaths
            .Where(p => !_scannedPackages.ContainsKey(p))
            .ToList();

        if (newFiles.Count == 0)
        {
            if (_scannedPackages.Count == 0)
            {
                MessageBox.Show(
                    "No se encontraron archivos compatibles (.xci, .nsp, .nsz, .xcz) en la selección.",
                    "Sin archivos compatibles",
                    MessageBoxButton.OK,
                    MessageBoxImage.Information);
            }
            return;
        }

        _droppedFoldersCount += expansion.FoldersAdded;
        _droppedDirectFilesCount += expansion.DirectFilesAdded;

        _isScanning = true;
        RefreshUiState();
        ScanningBar.Visibility = Visibility.Visible;
        ScanningProgressBar.Value = 0;
        ScanningStatusText.Text = $"Escaneando metadatos y Title IDs (0/{newFiles.Count} archivos)...";

        AppendLog($"[{DateTime.Now:HH:mm:ss}] Escaneando {newFiles.Count} archivo(s) nuevo(s) con nscb_rust --ADVfilelist...");

        int completed = 0;
        var semaphore = new SemaphoreSlim(4);
        var tasks = newFiles.Select(async filePath =>
        {
            await semaphore.WaitAsync();
            try
            {
                var info = await PackageScanner.InspectFileAsync(filePath, _backend);
                int done = Interlocked.Increment(ref completed);

                await Dispatcher.InvokeAsync(() =>
                {
                    if (info.IsValid)
                    {
                        _scannedPackages[info.FilePath] = info;
                        AppendLog($"  [{info.PrimaryRole}] [{info.PrimaryBaseTitleId}] {info.FileName} ({info.Format})");
                    }
                    else
                    {
                        _failedPackages.Add(info);
                        AppendLog($"  [ERROR LECTURA] {info.FileName}: {info.ErrorMessage}");
                    }

                    ScanningProgressBar.Value = (done * 100.0) / newFiles.Count;
                    ScanningStatusText.Text = $"Escaneando metadatos y Title IDs ({done}/{newFiles.Count} archivos)...";
                });
            }
            finally
            {
                semaphore.Release();
            }
        }).ToList();

        await Task.WhenAll(tasks);

        _isScanning = false;
        ScanningBar.Visibility = Visibility.Collapsed;

        RebuildGroupedCards();
        RefreshUiState();

        if (_failedPackages.Count > 0)
        {
            LogsSection.Visibility = Visibility.Visible;
        }
    }

    private void RebuildGroupedCards()
    {
        var grouped = TitleGrouper.GroupPackages(_scannedPackages.Values);

        _gameGroups.Clear();
        foreach (var group in grouped)
        {
            // Enrich title name from NUTDB if package NACP lacked one
            var nutMeta = _iconResolver.TryGetMetadata(group.BaseTitleId);
            if (nutMeta != null && !string.IsNullOrWhiteSpace(nutMeta.Name) &&
                group.TitleName.StartsWith("Switch Title ", StringComparison.Ordinal))
            {
                group.TitleName = nutMeta.Name;
            }

            _gameGroups.Add(group);
            _ = LoadIconForGroupAsync(group);
        }
    }

    private async Task LoadIconForGroupAsync(GameGroup group)
    {
        try
        {
            await _iconResolver.EnsureIndexLoadedAsync();
            var nutMeta = _iconResolver.TryGetMetadata(group.BaseTitleId);
            if (nutMeta != null && !string.IsNullOrWhiteSpace(nutMeta.Name) &&
                group.TitleName.StartsWith("Switch Title ", StringComparison.Ordinal))
            {
                await Dispatcher.InvokeAsync(() => group.TitleName = nutMeta.Name);
            }

            var icon = await _iconResolver.ResolveIconAsync(group.BaseTitleId);
            if (icon != null)
            {
                await Dispatcher.InvokeAsync(() => group.IconImage = icon);
            }
        }
        catch
        {
            // Keep monogram fallback cleanly
        }
    }

    // ==================== QUEUE MANAGEMENT ====================

    private void ClearList_Click(object sender, RoutedEventArgs e)
    {
        if (_isConverting || _isScanning) return;
        ResetToEmptyState();
    }

    private void RemoveGame_Click(object sender, RoutedEventArgs e)
    {
        if (_isConverting || _isScanning) return;
        if (sender is not System.Windows.Controls.Button btn || btn.Tag is not GameGroup target) return;

        foreach (var pkg in target.AllScannedFiles)
        {
            _scannedPackages.Remove(pkg.FilePath);
        }
        _gameGroups.Remove(target);

        if (_scannedPackages.Count == 0 && _failedPackages.Count == 0)
        {
            ResetToEmptyState();
            return;
        }

        RefreshUiState();
    }

    private void ResetToEmptyState()
    {
        _scannedPackages.Clear();
        _failedPackages.Clear();
        _gameGroups.Clear();
        _droppedFoldersCount = 0;
        _droppedDirectFilesCount = 0;
        _batchFinished = false;
        _outputFolder = string.Empty;
        OutputFolderTextBox.Text = string.Empty;

        _logBuffer.Clear();
        _logLineCount = 0;
        LogsTextBox.Clear();
        LogsCountText.Text = "• 0 líneas";
        LogsSection.Visibility = Visibility.Collapsed;
        SetLogsExpanded(false);

        RefreshUiState();
    }

    // ==================== DESTINATION FOLDER PICKER ====================

    private void OutputFolderTextBox_TextChanged(object sender, System.Windows.Controls.TextChangedEventArgs e)
    {
        var typed = OutputFolderTextBox.Text?.Trim() ?? string.Empty;
        if (!string.Equals(_outputFolder, typed, StringComparison.Ordinal))
        {
            _outputFolder = typed;
            RefreshUiState();
        }
    }

    private void BrowseOutput_Click(object sender, RoutedEventArgs e)
    {
        if (_isConverting) return;

        var dialog = new OpenFolderDialog
        {
            Title = "Selecciona la carpeta de destino para los archivos Super XCI",
            Multiselect = false
        };

        if (!string.IsNullOrWhiteSpace(_outputFolder) && Directory.Exists(_outputFolder))
        {
            dialog.InitialDirectory = _outputFolder;
        }
        else if (Directory.Exists(_backend.DefaultOutputDir))
        {
            dialog.InitialDirectory = _backend.DefaultOutputDir;
        }

        if (dialog.ShowDialog(this) == true && !string.IsNullOrWhiteSpace(dialog.FolderName))
        {
            _outputFolder = dialog.FolderName;
            OutputFolderTextBox.Text = _outputFolder;
            RefreshUiState();
        }
    }

    // ==================== STATE 3: BATCH CONVERSION ====================

    private async void StartConversion_Click(object sender, RoutedEventArgs e)
    {
        if (_isConverting || _isScanning) return;

        var readyGames = _gameGroups.Where(g => g.HasBase).ToList();
        if (readyGames.Count == 0 || string.IsNullOrWhiteSpace(_outputFolder))
            return;

        _backend = BackendLocator.Locate();
        UpdateBackendStatusVisual();
        if (!_backend.IsReady)
        {
            MessageBox.Show(
                "Verifica que nscb_rust.exe y keys\\prod.keys estén disponibles antes de iniciar la conversión.",
                "Backend no disponible",
                MessageBoxButton.OK,
                MessageBoxImage.Error);
            return;
        }

        _isConverting = true;
        _batchFinished = false;
        _betweenGamesCts = new CancellationTokenSource();
        _forceAbortCts = new CancellationTokenSource();

        // Prepare State 3 UI
        CancelBatchButton.Visibility = Visibility.Visible;
        CancelBatchButton.IsEnabled = true;
        CancelBatchButton.Content = "Cancelar entre juegos";
        ForceStopButton.Visibility = Visibility.Collapsed;
        OpenOutputButton.Visibility = Visibility.Collapsed;
        NewBatchButton.Visibility = Visibility.Collapsed;

        OverallProgressBar.Value = 0;
        BatchPercentText.Text = "0%";
        BatchHeadlineText.Text = $"Conversión en lote en curso (0 / {readyGames.Count})";
        BatchDetailText.Text = "Iniciando motor nscb_rust...";

        LogsSection.Visibility = Visibility.Visible;
        RefreshUiState();

        var groupsSnapshot = _gameGroups.ToList();

        BatchConversionSummary summary;
        try
        {
            summary = await Task.Run(() => _converter.ConvertBatchAsync(
                groupsSnapshot,
                _outputFolder,
                _backend,
                line => Dispatcher.InvokeAsync(() => AppendLog(line)),
                progress => Dispatcher.InvokeAsync(() =>
                {
                    OverallProgressBar.Value = progress.OverallPercent;
                    BatchPercentText.Text = $"{progress.OverallPercent:0}%";
                    BatchHeadlineText.Text = $"Conversión en lote ({progress.CurrentGameIndex} / {progress.TotalGames}) — {progress.CurrentGameTitle}";
                    BatchDetailText.Text = progress.PhaseMessage;
                }),
                (group, status, detail, pct) => Dispatcher.InvokeAsync(() =>
                {
                    group.Status = status;
                    group.StatusDetail = detail;
                    group.ItemProgress = pct;
                }),
                _betweenGamesCts.Token,
                _forceAbortCts.Token));
        }
        finally
        {
            _isConverting = false;
            _batchFinished = true;
            _betweenGamesCts?.Dispose();
            _forceAbortCts?.Dispose();
            _betweenGamesCts = null;
            _forceAbortCts = null;
        }

        // Update finished State 3 banner
        CancelBatchButton.Visibility = Visibility.Collapsed;
        ForceStopButton.Visibility = Visibility.Collapsed;
        OpenOutputButton.Visibility = Visibility.Visible;
        NewBatchButton.Visibility = Visibility.Visible;

        if (summary.WasCancelled)
        {
            BatchHeadlineText.Text = "Conversión cancelada";
            BatchDetailText.Text = $"{summary.Succeeded} Super XCI generados • {summary.Cancelled} cancelados • {summary.Failed} errores";
        }
        else if (summary.Failed > 0)
        {
            OverallProgressBar.Value = 100;
            BatchPercentText.Text = "100%";
            BatchHeadlineText.Text = $"Conversión finalizada con {summary.Failed} error(es)";
            BatchDetailText.Text = $"{summary.Succeeded} Super XCI generados • {summary.Failed} fallaron • Tiempo: {summary.Elapsed:mm\\:ss}";
            // Auto-expand backend logs when errors occur for immediate diagnostics
            SetLogsExpanded(true);
        }
        else
        {
            OverallProgressBar.Value = 100;
            BatchPercentText.Text = "100%";
            BatchHeadlineText.Text = $"Conversión completada ({summary.Succeeded} Super XCI generados)";
            BatchDetailText.Text = $"Todos los juegos válidos se empaquetaron correctamente en {_outputFolder} ({summary.Elapsed:mm\\:ss})";
        }

        RefreshUiState();
    }

    private void CancelBatch_Click(object sender, RoutedEventArgs e)
    {
        if (!_isConverting || _betweenGamesCts == null) return;

        _betweenGamesCts.Cancel();
        CancelBatchButton.IsEnabled = false;
        CancelBatchButton.Content = "Cancelando tras actual...";
        ForceStopButton.Visibility = Visibility.Visible;
        BatchDetailText.Text = "Se detendrá la cola automáticamente al terminar el juego en curso...";
        AppendLog($"[{DateTime.Now:HH:mm:ss}] [AVISO] Cancelación solicitada: la cola se detendrá al finalizar el juego actual.");
    }

    private void ForceStop_Click(object sender, RoutedEventArgs e)
    {
        if (!_isConverting || _forceAbortCts == null) return;

        var res = MessageBox.Show(
            "¿Detener inmediatamente el proceso actual de nscb_rust?\nLos archivos temporales del juego en curso se limpiarán automáticamente.",
            "Detener ahora",
            MessageBoxButton.YesNo,
            MessageBoxImage.Warning);

        if (res != MessageBoxResult.Yes) return;

        ForceStopButton.IsEnabled = false;
        _forceAbortCts.Cancel();
        _converter.ForceKillCurrentProcess();
    }

    private void OpenOutputFolder_Click(object sender, RoutedEventArgs e)
    {
        if (string.IsNullOrWhiteSpace(_outputFolder) || !Directory.Exists(_outputFolder))
            return;

        try
        {
            Process.Start(new ProcessStartInfo
            {
                FileName = "explorer.exe",
                Arguments = $"\"{_outputFolder}\"",
                UseShellExecute = true
            });
        }
        catch
        {
            // Ignore shell launch error
        }
    }

    private void NewBatch_Click(object sender, RoutedEventArgs e)
    {
        if (_isConverting) return;
        ResetToEmptyState();
    }

    // ==================== LOG PANEL ====================

    private void AppendLog(string line)
    {
        if (_logBuffer.Length > 0)
            _logBuffer.AppendLine();
        _logBuffer.Append(line);
        _logLineCount++;

        LogsTextBox.Text = _logBuffer.ToString();
        LogsTextBox.ScrollToEnd();
        LogsCountText.Text = _logLineCount == 1 ? "• 1 línea" : $"• {_logLineCount} líneas";
    }

    private void ToggleLogs_Click(object sender, RoutedEventArgs e) => SetLogsExpanded(!_logsExpanded);

    private void OpenLogsFromBadge_Click(object sender, MouseButtonEventArgs e)
    {
        LogsSection.Visibility = Visibility.Visible;
        SetLogsExpanded(true);
    }

    private void SetLogsExpanded(bool expanded)
    {
        _logsExpanded = expanded;
        LogsTextBox.Visibility = expanded ? Visibility.Visible : Visibility.Collapsed;
        CopyLogsButton.Visibility = expanded ? Visibility.Visible : Visibility.Collapsed;
        LogsChevron.Text = expanded ? "▾" : "▸";
        if (expanded)
            LogsTextBox.ScrollToEnd();
    }

    private void CopyLogs_Click(object sender, RoutedEventArgs e)
    {
        try
        {
            Clipboard.SetText(_logBuffer.ToString());
            CopyLogsButton.Content = "¡Copiado!";
            _ = Task.Delay(1400).ContinueWith(_ => Dispatcher.InvokeAsync(() => CopyLogsButton.Content = "Copiar logs"));
        }
        catch
        {
            // Clipboard temporarily locked
        }
    }

    // ==================== CENTRAL 3-STATE UI SYNCHRONIZER ====================

    private void RefreshUiState()
    {
        bool hasAnyContent = _gameGroups.Count > 0 || _isScanning || _isConverting || _batchFinished;

        // 1. State panels visibility
        if (!hasAnyContent)
        {
            // STATE 1: Initial empty state
            EmptyDropzonePanel.Visibility = Visibility.Visible;
            CompactDropzonePanel.Visibility = Visibility.Collapsed;
            BatchProgressPanel.Visibility = Visibility.Collapsed;
            GamesListSection.Visibility = Visibility.Collapsed;
        }
        else if (_isConverting || _batchFinished)
        {
            // STATE 3: Batch Conversion (active or summary)
            EmptyDropzonePanel.Visibility = Visibility.Collapsed;
            CompactDropzonePanel.Visibility = Visibility.Collapsed;
            BatchProgressPanel.Visibility = Visibility.Visible;
            GamesListSection.Visibility = Visibility.Visible;
        }
        else
        {
            // STATE 2: Files loaded
            EmptyDropzonePanel.Visibility = Visibility.Collapsed;
            CompactDropzonePanel.Visibility = Visibility.Visible;
            BatchProgressPanel.Visibility = Visibility.Collapsed;
            GamesListSection.Visibility = Visibility.Visible;
        }

        // 2. Compact dropzone summary
        int totalValidFiles = _scannedPackages.Count;
        var dropOrigin = _droppedFoldersCount > 0
            ? (_droppedFoldersCount == 1 ? "1 carpeta añadida" : $"{_droppedFoldersCount} carpetas añadidas")
            : (_droppedDirectFilesCount == 1 ? "1 archivo añadido" : $"{_droppedDirectFilesCount} archivos añadidos");

        ScanSummaryHeadline.Text =
            $"{dropOrigin} ({totalValidFiles} {(totalValidFiles == 1 ? "archivo escaneado" : "archivos escaneados")} y agrupados por Title ID)";
        ClearListButton.IsEnabled = !_isScanning && !_isConverting;

        // 3. Games list header & scan error badge
        int totalGroups = _gameGroups.Count;
        GamesListHeader.Text =
            $"Juegos detectados y componentes agrupados ({totalGroups} {(totalGroups == 1 ? "juego detectado" : "juegos detectados")})";

        if (_failedPackages.Count > 0)
        {
            ScanErrorsBadge.Visibility = Visibility.Visible;
            ScanErrorsBadgeText.Text = _failedPackages.Count == 1
                ? "⚠ 1 archivo con error (ver logs)"
                : $"⚠ {_failedPackages.Count} archivos con error (ver logs)";
        }
        else
        {
            ScanErrorsBadge.Visibility = Visibility.Collapsed;
        }

        // 4. Output folder section (strictly disabled in State 1, enabled in State 2, locked in State 3)
        bool hasGamesLoaded = _gameGroups.Count > 0;
        bool outputControlsEnabled = hasGamesLoaded && !_isScanning && !_isConverting && !_batchFinished;

        OutputFolderTextBox.IsEnabled = outputControlsEnabled;
        BrowseOutputButton.IsEnabled = outputControlsEnabled;
        OutputHelperCaption.Visibility = hasGamesLoaded ? Visibility.Visible : Visibility.Collapsed;

        if (!string.IsNullOrWhiteSpace(_outputFolder))
        {
            OutputPlaceholderText.Visibility = Visibility.Collapsed;
        }
        else
        {
            OutputPlaceholderText.Visibility = Visibility.Visible;
            OutputPlaceholderText.Text = hasGamesLoaded
                ? "Selecciona la carpeta donde se guardarán los Super XCI..."
                : "Se habilitará tras arrastrar los archivos...";
        }

        // 5. Footer summary & primary CTA button
        var readyGames = _gameGroups.Where(g => g.HasBase).ToList();
        int readyCount = readyGames.Count;
        int orphanCount = _gameGroups.Count - readyCount;
        int readyFilesCount = readyGames.Sum(g => g.MergeInputFileCount);
        long totalOutputBytes = readyGames.Sum(g => g.EstimatedOutputBytes);
        bool anyApprox = readyGames.Any(g => g.HasApproximateSize);

        if (!hasGamesLoaded)
        {
            FooterSummaryText.Text = _isScanning
                ? "Analizando archivos con nscb_rust..."
                : "0 juegos detectados • Arrastra carpetas para comenzar";
        }
        else
        {
            var sizePrefix = anyApprox ? "~" : string.Empty;
            var gamesWord = readyCount == 1 ? "juego listo" : "juegos listos";
            var filesWord = readyFilesCount == 1 ? "archivo" : "archivos";
            var summary = $"{readyCount} {gamesWord} • {readyFilesCount} {filesWord} • {sizePrefix}{GameGroup.FormatBytes(totalOutputBytes)} salida total";
            if (orphanCount > 0)
            {
                summary += orphanCount == 1 ? " • 1 sin juego base" : $" • {orphanCount} sin juego base";
            }
            FooterSummaryText.Text = summary;
        }

        bool hasOutputSelected = !string.IsNullOrWhiteSpace(_outputFolder);
        bool canStart = readyCount > 0 && hasOutputSelected && !_isScanning && !_isConverting && !_batchFinished && _backend.IsReady;

        StartConversionButton.IsEnabled = canStart;

        if (_isConverting)
        {
            StartButtonTitle.Text = "CONVIRTIENDO...";
            StartButtonSubtitle.Text = "Generando Super XCI en segundo plano";
        }
        else if (_batchFinished)
        {
            StartButtonTitle.Text = "LOTE FINALIZADO";
            StartButtonSubtitle.Text = "Pulsa 'Nuevo lote' para iniciar otro";
        }
        else if (!hasGamesLoaded)
        {
            StartButtonTitle.Text = "INICIAR CONVERSIÓN";
            StartButtonSubtitle.Text = _isScanning ? "Escaneando archivos..." : "Esperando archivos...";
        }
        else if (readyCount == 0)
        {
            StartButtonTitle.Text = "INICIAR CONVERSIÓN";
            StartButtonSubtitle.Text = "Falta archivo BASE para convertir";
        }
        else if (!hasOutputSelected)
        {
            StartButtonTitle.Text = "INICIAR CONVERSIÓN";
            StartButtonSubtitle.Text = "Elige carpeta de destino...";
        }
        else
        {
            StartButtonTitle.Text = "INICIAR CONVERSIÓN";
            StartButtonSubtitle.Text = readyCount == 1
                ? "Fusionar 1 juego en 1 archivo Super XCI"
                : $"Fusionar {readyCount} juegos en {readyCount} archivos Super XCI";
        }
    }
}
