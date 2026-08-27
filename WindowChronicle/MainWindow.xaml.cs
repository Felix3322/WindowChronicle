using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using System.Runtime.InteropServices;
using Windows.Graphics;
using Windows.UI;
using WindowChronicle.ViewModels;

namespace WindowChronicle;

/// <summary>
/// 界面结构全部在 MainWindow.xaml 里，这里只做三件事：窗口外观、把控件事件
/// 转成调度器动作、把调度器回调转成 ViewModel 状态。
/// </summary>
public sealed partial class MainWindow : Window
{
    private readonly SessionStartInfo _session;
    private readonly bool _startMinimized;
    private readonly CaptureScheduler _scheduler;
    private readonly ChronicleSettings _settings;
    private readonly string _recordsRoot;
    private readonly DispatcherTimer _countdownTimer = new() { Interval = TimeSpan.FromSeconds(1) };
    private string? _lastSnapshotPath;
    private PreviewWindow? _previewWindow;
    private nint _hWnd;
    private nint _previousWindowProc;
    private NativeMethods.WindowProc? _windowProc;

    public MainWindow() : this(new SessionStartInfo(), false, AppPaths.Records, true)
    {
    }

    internal MainWindow(SessionStartInfo session, bool startMinimized, string? recordsRoot = null,
        bool startScheduler = true, bool? blockEndSessionOverride = null)
    {
        _session = session;
        _startMinimized = startMinimized;
        _lastSnapshotPath = session.LastSnapshotPath;
        _settings = SettingsStore.Load();
        if (blockEndSessionOverride.HasValue)
            _settings.BlockEndSession = blockEndSessionOverride.Value;
        _recordsRoot = recordsRoot ?? AppPaths.Records;

        ViewModel = new MainViewModel(_settings, _recordsRoot, StartupRegistration.IsEnabled());
        ViewModel.IntervalChanged += OnIntervalChanged;
        ViewModel.ShutdownProtectionChanged += OnShutdownProtectionChanged;
        ViewModel.AutoStartFailed += OnAutoStartFailed;

        InitializeComponent();
        Title = "窗口足迹";
        SystemBackdrop = new MicaBackdrop();
        ExtendsContentIntoTitleBar = true;
        SetTitleBar(AppTitleBar);
        ConfigureWindowChrome();
        AppWindow.Resize(new SizeInt32(980, 860));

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
            ViewModel.SetSuspended("预览模式", "此实例只用于界面预览，未启动定时记录");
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

        if (_startMinimized && AppWindow.Presenter is OverlappedPresenter presenter)
            presenter.Minimize();
    }

    // ------------------------------------------------------------------ 动作

    private void CaptureNowButton_Click(object sender, RoutedEventArgs e)
    {
        _scheduler.RequestCaptureNow();
        ViewModel.ShowMessage("已请求立即记录。", InfoBarSeverity.Informational);
    }

    private void PauseButton_Click(object sender, RoutedEventArgs e)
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
                recovery ? "检测到异常中断，但还没有可浏览的记录。" : "还没有可浏览的记录。",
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

    private void OnAutoStartFailed(Exception exception)
    {
        ViewModel.ResetAutoStart(StartupRegistration.IsEnabled());
        ViewModel.ShowMessage("修改自启动失败：" + exception.Message, InfoBarSeverity.Error);
    }

    private void ApplyShutdownProtection()
    {
        if (_hWnd == 0)
            return;
        bool ok = _settings.BlockEndSession
            ? NativeMethods.ShutdownBlockReasonCreate(_hWnd, "窗口足迹已开启关机保护。请先在应用中关闭此功能。")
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
        if (message == NativeMethods.WmQueryEndSession && _settings.BlockEndSession)
        {
            NativeMethods.ShutdownBlockReasonCreate(hWnd, "窗口足迹已开启关机保护。请先在应用中关闭此功能。");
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
        _previewWindow?.Close();
        _scheduler.Dispose();
        if (_hWnd != 0)
            NativeMethods.ShutdownBlockReasonDestroy(_hWnd);
        CrashState.MarkCleanExit();
        if (_hWnd != 0 && _previousWindowProc != 0)
            NativeMethods.SetWindowLongPtr(_hWnd, NativeMethods.GwlWndProc, _previousWindowProc);
    }
}
