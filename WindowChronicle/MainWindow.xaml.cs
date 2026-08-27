using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using System.Runtime.InteropServices;
using Windows.Graphics;
using Windows.UI;
using WindowChronicle.Localization;
using WindowChronicle.ViewModels;

namespace WindowChronicle;

/// <summary>
/// 界面结构全部在 MainWindow.xaml 里，这里只做四件事：窗口外观、通知区域、
/// 把控件事件转成调度器动作、把调度器回调转成 ViewModel 状态。
/// </summary>
public sealed partial class MainWindow : Window
{
    private readonly SessionStartInfo _session;
    private readonly bool _startMinimized;
    private readonly CaptureScheduler _scheduler;
    private readonly ChronicleSettings _settings;
    private readonly string _recordsRoot;
    private readonly bool _trayEnabled;
    private readonly DispatcherTimer _countdownTimer = new() { Interval = TimeSpan.FromSeconds(1) };
    private TrayIcon? _tray;
    private string? _lastSnapshotPath;
    private PreviewWindow? _previewWindow;
    private nint _hWnd;
    private nint _previousWindowProc;
    private NativeMethods.WindowProc? _windowProc;
    private bool _exiting;

    public MainWindow() : this(new SessionStartInfo(), false, AppPaths.Records, true)
    {
    }

    internal MainWindow(SessionStartInfo session, bool startMinimized, string? recordsRoot = null,
        bool startScheduler = true, bool? blockEndSessionOverride = null,
        AppLanguage? languageOverride = null, bool forceTray = false)
    {
        _session = session;
        _startMinimized = startMinimized;
        _lastSnapshotPath = session.LastSnapshotPath;
        _settings = SettingsStore.Load();
        if (blockEndSessionOverride.HasValue)
            _settings.BlockEndSession = blockEndSessionOverride.Value;
        _recordsRoot = recordsRoot ?? AppPaths.Records;
        // 预览实例不占用通知区域，免得桌面上多出一个假图标。
        _trayEnabled = startScheduler || forceTray;
        if (languageOverride.HasValue)
            _settings.Language = languageOverride.Value;

        LocalizedStrings.Instance.Apply(_settings.Language);
        ViewModel = new MainViewModel(_settings, _recordsRoot, StartupRegistration.IsEnabled());
        ViewModel.IntervalChanged += OnIntervalChanged;
        ViewModel.ShutdownProtectionChanged += OnShutdownProtectionChanged;
        ViewModel.MinimizeToTrayChanged += OnMinimizeToTrayChanged;
        ViewModel.AutoStartFailed += OnAutoStartFailed;

        InitializeComponent();
        RootGrid.DataContext = LocalizedStrings.Instance;
        Title = "Window Chronicle";
        SystemBackdrop = new MicaBackdrop();
        ExtendsContentIntoTitleBar = true;
        SetTitleBar(AppTitleBar);
        ConfigureWindowChrome();
        AppWindow.Resize(new SizeInt32(1000, 940));
        RefreshLanguageMenu();

        CaptureService service = new(_recordsRoot, recordsRoot is null);
        _scheduler = new CaptureScheduler(service, TimeSpan.FromMinutes(_settings.CaptureIntervalMinutes));
        _scheduler.CaptureStarted += OnCaptureStarted;
        _scheduler.CaptureCompleted += OnCaptureCompleted;
        _scheduler.CaptureFailed += OnCaptureFailed;

        RootGrid.Loaded += MainWindow_Loaded;
        Closed += MainWindow_Closed;
        HookWindowProcedure();
        ApplyShutdownProtection();

        ViewModel.SeedFromHistory(HistoryManager.ListSnapshots(_recordsRoot, 1).FirstOrDefault()?.DirectoryPath);
        _countdownTimer.Tick += (_, _) => ViewModel.Tick();

        if (startScheduler)
        {
            _scheduler.Start();
            ViewModel.SetNextCapture(NextCaptureAt());
            _countdownTimer.Start();
        }
        else
        {
            ViewModel.SetSuspended();
        }
    }

    public MainViewModel ViewModel { get; }

    private DateTimeOffset NextCaptureAt() =>
        DateTimeOffset.Now.AddMinutes(_settings.CaptureIntervalMinutes);

    private void ConfigureWindowChrome()
    {
        if (!AppWindowTitleBar.IsCustomizationSupported())
            return;
        AppWindow.TitleBar.ButtonBackgroundColor = Colors.Transparent;
        AppWindow.TitleBar.ButtonInactiveBackgroundColor = Colors.Transparent;
        AppWindow.TitleBar.ButtonHoverBackgroundColor = Color.FromArgb(24, 128, 128, 128);
    }

    private void MainWindow_Loaded(object sender, RoutedEventArgs e)
    {
        if (_session.PreviousRunWasUnclean)
        {
            ShowPreview(recovery: true);
            return;
        }

        if (!_startMinimized)
            return;

        // 开机自启时不弹窗：能收进通知区域就收，否则退回最小化。
        if (_trayEnabled && _settings.MinimizeToTray)
            HideToTray();
        else if (AppWindow.Presenter is OverlappedPresenter presenter)
            presenter.Minimize();
    }

    // ---------------------------------------------------------------- 语言

    private void RefreshLanguageMenu()
    {
        LanguageAutoItem.Text = LocalizedStrings.Get("LanguageAuto");
        LanguageEnglishItem.Text = LocalizedStrings.Get("LanguageEnglish");
        LanguageChineseItem.Text = LocalizedStrings.Get("LanguageChinese");
        LanguageAutoItem.IsChecked = _settings.Language == AppLanguage.Auto;
        LanguageEnglishItem.IsChecked = _settings.Language == AppLanguage.English;
        LanguageChineseItem.IsChecked = _settings.Language == AppLanguage.Chinese;
    }

    private void SwitchLanguage(AppLanguage language)
    {
        ViewModel.ApplyLanguage(language, persist: true);
        RefreshLanguageMenu();
        _previewWindow?.RefreshLanguage();
        _tray?.Update();
    }

    /// <summary>冒烟测试用：走一遍收进通知区域再还原，回报每一步的结果。</summary>
    internal string RunTrayProbe()
    {
        EnsureTray();
        bool added = _tray?.IsAdded ?? false;
        HideToTray();
        bool hidden = !NativeMethods.IsWindowVisible(_hWnd);
        RestoreFromTray();
        bool restored = NativeMethods.IsWindowVisible(_hWnd);
        return $"tray-added={(added ? 1 : 0)}\r\nwindow-visible={(hidden ? 0 : 1)}\r\n"
            + $"window-alive=1\r\nrestored-visible={(restored ? 1 : 0)}\r\n";
    }

    private void LanguageAutoItem_Click(object sender, RoutedEventArgs e) => SwitchLanguage(AppLanguage.Auto);

    private void LanguageEnglishItem_Click(object sender, RoutedEventArgs e) => SwitchLanguage(AppLanguage.English);

    private void LanguageChineseItem_Click(object sender, RoutedEventArgs e) => SwitchLanguage(AppLanguage.Chinese);

    // ------------------------------------------------------------ 通知区域

    private void EnsureTray()
    {
        if (!_trayEnabled || _hWnd == 0)
            return;
        _tray ??= new TrayIcon(_hWnd);
        _tray.Show(AccentColor(), OnAccentColor());
    }

    private void HideToTray()
    {
        EnsureTray();
        NativeMethods.ShowWindow(_hWnd, SwHide);
    }

    private void RestoreFromTray()
    {
        NativeMethods.ShowWindow(_hWnd, SwShow);
        NativeMethods.ShowWindow(_hWnd, NativeMethods.SwRestore);
        NativeMethods.SetForegroundWindow(_hWnd);
    }

    private void HandleTrayCommand(TrayCommand command)
    {
        switch (command)
        {
            case TrayCommand.Show:
                RestoreFromTray();
                break;
            case TrayCommand.CaptureNow:
                _scheduler.RequestCaptureNow();
                break;
            case TrayCommand.TogglePause:
                TogglePause();
                break;
            case TrayCommand.Exit:
                _exiting = true;
                Close();
                break;
        }
    }

    /// <summary>托盘图标用 System.Drawing 绘制，这里把 Fluent 强调色转过去。</summary>
    private static System.Drawing.Color AccentColor()
    {
        if (Application.Current.Resources.TryGetValue("AccentFillColorDefaultBrush", out object value) &&
            value is SolidColorBrush brush)
        {
            Color accent = brush.Color;
            return System.Drawing.Color.FromArgb(accent.A, accent.R, accent.G, accent.B);
        }
        return System.Drawing.Color.FromArgb(255, 0, 95, 184);
    }

    private static System.Drawing.Color OnAccentColor()
    {
        System.Drawing.Color accent = AccentColor();
        double luminance = 0.2126 * accent.R + 0.7152 * accent.G + 0.0722 * accent.B;
        return luminance > 140 ? System.Drawing.Color.Black : System.Drawing.Color.White;
    }

    // ------------------------------------------------------------------ 动作

    private void CaptureNowButton_Click(object sender, RoutedEventArgs e)
    {
        _scheduler.RequestCaptureNow();
        ViewModel.ShowMessage(LocalizedStrings.Get("MessageCaptureRequested"), InfoBarSeverity.Informational);
    }

    private void PauseButton_Click(object sender, RoutedEventArgs e) => TogglePause();

    private void TogglePause()
    {
        if (_scheduler.IsPaused)
        {
            _scheduler.Resume();
            ViewModel.SetPaused(false, NextCaptureAt());
            _countdownTimer.Start();
        }
        else
        {
            _scheduler.Pause();
            ViewModel.SetPaused(true, null);
            _countdownTimer.Stop();
        }
    }

    private void OpenRecordsButton_Click(object sender, RoutedEventArgs e) =>
        ShellActions.OpenFolder(_recordsRoot);

    private void PreviewButton_Click(object sender, RoutedEventArgs e) => ShowPreview(recovery: false);

    private void ShowPreview(bool recovery)
    {
        if (_previewWindow is not null)
        {
            _previewWindow.Activate();
            return;
        }

        List<HistoryEntry> entries = HistoryManager.ListSnapshots(_recordsRoot);
        if (!string.IsNullOrWhiteSpace(_lastSnapshotPath) && Directory.Exists(_lastSnapshotPath) &&
            entries.All(entry => !string.Equals(entry.DirectoryPath, _lastSnapshotPath,
                StringComparison.OrdinalIgnoreCase)))
        {
            entries.Insert(0, new HistoryEntry
            {
                DirectoryPath = _lastSnapshotPath,
                DisplayName = Path.GetFileName(_lastSnapshotPath)
            });
        }
        if (entries.Count == 0)
        {
            ViewModel.ShowMessage(
                LocalizedStrings.Get(recovery ? "MessageNoRecordsRecovery" : "MessageNoRecords"),
                recovery ? InfoBarSeverity.Warning : InfoBarSeverity.Informational);
            return;
        }

        _previewWindow = new PreviewWindow(entries, recovery, _lastSnapshotPath);
        _previewWindow.Closed += (_, _) => _previewWindow = null;
        _previewWindow.Activate();
    }

    // ------------------------------------------------ ViewModel 事件与调度器

    private void OnIntervalChanged(int minutes)
    {
        _scheduler.SetInterval(TimeSpan.FromMinutes(minutes));
        if (!_scheduler.IsPaused)
            ViewModel.SetNextCapture(NextCaptureAt());
    }

    private void OnShutdownProtectionChanged(bool enabled) => ApplyShutdownProtection();

    private void OnMinimizeToTrayChanged(bool enabled)
    {
        // 关掉开关时立刻收回图标，窗口本来就在前台。
        if (!enabled)
            _tray?.Remove();
    }

    private void OnAutoStartFailed(Exception exception)
    {
        ViewModel.ResetAutoStart(StartupRegistration.IsEnabled());
        ViewModel.ShowMessage(LocalizedStrings.Format("MessageAutoStartFailed", exception.Message),
            InfoBarSeverity.Error);
    }

    private void ApplyShutdownProtection()
    {
        if (_hWnd == 0)
            return;
        bool ok = _settings.BlockEndSession
            ? NativeMethods.ShutdownBlockReasonCreate(_hWnd, LocalizedStrings.Get("ShutdownBlockReason"))
            : NativeMethods.ShutdownBlockReasonDestroy(_hWnd);
        if (!ok && _settings.BlockEndSession)
            Log.Write("注册关机阻止原因失败，Win32=" + Marshal.GetLastWin32Error());
    }

    private void OnCaptureStarted()
    {
        DispatcherQueue.TryEnqueue(ViewModel.BeginCapture);
    }

    private void OnCaptureCompleted(CaptureResult result)
    {
        DispatcherQueue.TryEnqueue(() =>
        {
            _lastSnapshotPath = result.DirectoryPath;
            ViewModel.CompleteCapture(result, _scheduler.IsPaused ? null : NextCaptureAt());
        });
    }

    private void OnCaptureFailed(Exception exception)
    {
        DispatcherQueue.TryEnqueue(() => ViewModel.FailCapture(exception.Message));
    }

    // ---------------------------------------------------------- 窗口过程钩子

    private void HookWindowProcedure()
    {
        _hWnd = WinRT.Interop.WindowNative.GetWindowHandle(this);
        _windowProc = WindowProcedure;
        nint pointer = Marshal.GetFunctionPointerForDelegate(_windowProc);
        _previousWindowProc = NativeMethods.SetWindowLongPtr(_hWnd, NativeMethods.GwlWndProc, pointer);
    }

    private nint WindowProcedure(nint hWnd, uint message, nint wParam, nint lParam)
    {
        if (message == TrayIcon.CallbackMessage)
        {
            uint mouseMessage = (uint)(lParam & 0xFFFF);
            if (mouseMessage is WmLButtonUp or WmLButtonDblClk)
                RestoreFromTray();
            else if (mouseMessage is WmRButtonUp or WmContextMenu)
                HandleTrayCommand(_tray?.ShowMenu(_scheduler.IsPaused) ?? TrayCommand.None);
            return 0;
        }

        // 开启“关闭到托盘”后，关闭按钮只是收起窗口，记录继续进行。
        if (message == WmClose && !_exiting && _trayEnabled && _settings.MinimizeToTray)
        {
            HideToTray();
            return 0;
        }

        if (message == NativeMethods.WmQueryEndSession && _settings.BlockEndSession)
        {
            NativeMethods.ShutdownBlockReasonCreate(hWnd, LocalizedStrings.Get("ShutdownBlockReason"));
            return 0;
        }
        bool forcedCriticalEnd = _settings.BlockEndSession &&
                                 (lParam.ToInt64() & NativeMethods.EndSessionCritical) != 0;
        if (message == NativeMethods.WmEndSession && wParam != 0 && !forcedCriticalEnd)
            CrashState.MarkCleanExit();
        return NativeMethods.CallWindowProc(_previousWindowProc, hWnd, message, wParam, lParam);
    }

    private void MainWindow_Closed(object sender, WindowEventArgs args)
    {
        _countdownTimer.Stop();
        _tray?.Dispose();
        _previewWindow?.Close();
        _scheduler.Dispose();
        if (_hWnd != 0)
            NativeMethods.ShutdownBlockReasonDestroy(_hWnd);
        CrashState.MarkCleanExit();
        if (_hWnd != 0 && _previousWindowProc != 0)
            NativeMethods.SetWindowLongPtr(_hWnd, NativeMethods.GwlWndProc, _previousWindowProc);
    }

    private const int SwHide = 0;
    private const int SwShow = 5;
    private const uint WmClose = 0x0010;
    private const uint WmLButtonUp = 0x0202;
    private const uint WmLButtonDblClk = 0x0203;
    private const uint WmRButtonUp = 0x0205;
    private const uint WmContextMenu = 0x007B;
}
