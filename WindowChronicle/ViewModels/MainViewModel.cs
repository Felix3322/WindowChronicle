using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using System.ComponentModel;
using System.Runtime.CompilerServices;

namespace WindowChronicle.ViewModels;

public enum CaptureState
{
    Running,
    Capturing,
    Paused,
    Failed
}

/// <summary>
/// 主窗口的全部可视状态。界面通过 x:Bind 单向读取这里的属性，设置项则
/// 双向绑定并在 setter 里落盘，窗口只负责响应下面几个事件。
/// </summary>
public sealed class MainViewModel : INotifyPropertyChanged
{
    private readonly ChronicleSettings _settings;
    private bool _loading = true;

    private CaptureState _state = CaptureState.Running;
    private string _statusTitle = "正在启动…";
    private string _statusDetail = "";
    private string _lastCapture = "尚无";
    private string _windowCount = "—";
    private string _screenshotCount = "—";
    private string _explorerTabCount = "—";
    private string _recordsPath = "";
    private string _messageText = "";
    private InfoBarSeverity _messageSeverity = InfoBarSeverity.Informational;
    private bool _messageOpen;
    private DateTimeOffset? _nextCaptureAt;

    internal MainViewModel(ChronicleSettings settings, string recordsRoot, bool autoStartEnabled)
    {
        _settings = settings;
        _recordsPath = recordsRoot;
        AutoStartEnabled = autoStartEnabled;
        _loading = false;
        RefreshStatusText();
    }

    public event PropertyChangedEventHandler? PropertyChanged;

    /// <summary>记录间隔发生变化，调度器需要重设定时器。</summary>
    public event Action<int>? IntervalChanged;

    /// <summary>关机保护开关发生变化。</summary>
    public event Action<bool>? ShutdownProtectionChanged;

    /// <summary>自启动写注册表失败，窗口需要把开关拨回真实状态。</summary>
    public event Action<Exception>? AutoStartFailed;

    // ---------------------------------------------------------------- 状态

    public CaptureState State
    {
        get => _state;
        private set
        {
            if (!SetField(ref _state, value))
                return;
            OnPropertyChanged(nameof(StatusBrush));
            OnPropertyChanged(nameof(CanCaptureNow));
        }
    }

    public string StatusTitle
    {
        get => _statusTitle;
        private set => SetField(ref _statusTitle, value);
    }

    public string StatusDetail
    {
        get => _statusDetail;
        private set => SetField(ref _statusDetail, value);
    }

    /// <summary>状态圆点的颜色，直接取 Fluent 的系统语义色。</summary>
    public Brush StatusBrush => ThemeBrush(_state switch
    {
        CaptureState.Capturing => "AccentFillColorDefaultBrush",
        CaptureState.Paused => "SystemFillColorCautionBrush",
        CaptureState.Failed => "SystemFillColorCriticalBrush",
        _ => "SystemFillColorSuccessBrush"
    });

    public bool IsPaused { get; private set; }

    public bool CanCaptureNow => _state != CaptureState.Capturing && !IsPaused;

    public string PauseLabel => IsPaused ? "继续" : "暂停";

    // Segoe Fluent Icons: E768 = Play, E769 = Pause
    public string PauseGlyph => IsPaused ? "\uE768" : "\uE769";

    // ---------------------------------------------------------------- 指标

    public string LastCapture
    {
        get => _lastCapture;
        private set => SetField(ref _lastCapture, value);
    }

    public string WindowCount
    {
        get => _windowCount;
        private set => SetField(ref _windowCount, value);
    }

    public string ScreenshotCount
    {
        get => _screenshotCount;
        private set => SetField(ref _screenshotCount, value);
    }

    public string ExplorerTabCount
    {
        get => _explorerTabCount;
        private set => SetField(ref _explorerTabCount, value);
    }

    public string RecordsPath
    {
        get => _recordsPath;
        private set => SetField(ref _recordsPath, value);
    }

    // ---------------------------------------------------------------- 设置

    public double IntervalMinutes
    {
        get => _settings.CaptureIntervalMinutes;
        set
        {
            if (_loading || double.IsNaN(value))
                return;
            int minutes = Math.Clamp((int)Math.Round(value), 1, 1440);
            if (minutes == _settings.CaptureIntervalMinutes)
                return;
            _settings.CaptureIntervalMinutes = minutes;
            SettingsStore.SaveInterval(minutes);
            OnPropertyChanged();
            RefreshStatusText();
            IntervalChanged?.Invoke(minutes);
        }
    }

    public double RetentionDays
    {
        get => _settings.RetentionDays;
        set
        {
            if (_loading || double.IsNaN(value))
                return;
            int days = Math.Clamp((int)Math.Round(value), 0, 3650);
            if (days == _settings.RetentionDays)
                return;
            _settings.RetentionDays = days;
            SettingsStore.SaveRetention(days);
            OnPropertyChanged();
            ShowMessage(days == 0
                ? "已关闭历史自动清理，记录会一直保留。"
                : $"将保留最近 {days} 天记录，下次记录完成后清理。", InfoBarSeverity.Informational);
        }
    }

    private bool _autoStartEnabled;

    public bool AutoStartEnabled
    {
        get => _autoStartEnabled;
        set
        {
            if (!SetField(ref _autoStartEnabled, value) || _loading)
                return;
            try
            {
                StartupRegistration.SetEnabled(value);
                ShowMessage(value ? "已启用登录后自动启动。" : "已关闭登录后自动启动。", InfoBarSeverity.Success);
            }
            catch (Exception ex)
            {
                Log.Write("修改自启动设置失败: " + ex);
                AutoStartFailed?.Invoke(ex);
            }
        }
    }

    public bool BlockEndSession
    {
        get => _settings.BlockEndSession;
        set
        {
            if (_loading || value == _settings.BlockEndSession)
                return;
            _settings.BlockEndSession = value;
            SettingsStore.SaveBlockEndSession(value);
            OnPropertyChanged();
            ShutdownProtectionChanged?.Invoke(value);
            ShowMessage(value
                    ? "已阻止普通的关机、重启和注销；系统仍可强制结束应用。"
                    : "已允许关机、重启和注销。",
                value ? InfoBarSeverity.Warning : InfoBarSeverity.Success);
        }
    }

    // ------------------------------------------------------------ 提示信息

    public string MessageText
    {
        get => _messageText;
        private set => SetField(ref _messageText, value);
    }

    public InfoBarSeverity MessageSeverity
    {
        get => _messageSeverity;
        private set => SetField(ref _messageSeverity, value);
    }

    public bool MessageOpen
    {
        get => _messageOpen;
        set => SetField(ref _messageOpen, value);
    }

    public void ShowMessage(string message, InfoBarSeverity severity)
    {
        MessageText = message;
        MessageSeverity = severity;
        MessageOpen = true;
    }

    // ------------------------------------------------------------ 状态迁移

    public void SetSuspended(string title, string detail)
    {
        State = CaptureState.Paused;
        StatusTitle = title;
        StatusDetail = detail;
    }

    public void BeginCapture()
    {
        State = CaptureState.Capturing;
        StatusTitle = "正在记录";
        StatusDetail = "正在保存桌面、窗口与资源管理器标签";
        OnPropertyChanged(nameof(CanCaptureNow));
    }

    internal void CompleteCapture(CaptureResult result, DateTimeOffset? nextCaptureAt)
    {
        LastCapture = DateTime.Now.ToString("HH:mm");
        WindowCount = result.WindowCount.ToString();
        ScreenshotCount = result.ScreenshotCount.ToString();
        ExplorerTabCount = result.ExplorerTabCount.ToString();
        _nextCaptureAt = nextCaptureAt;
        State = IsPaused ? CaptureState.Paused : CaptureState.Running;
        RefreshStatusText();
        if (result.Warnings.Count > 0)
            ShowMessage(string.Join("；", result.Warnings), InfoBarSeverity.Warning);
    }

    /// <summary>没有本次结果时，用最近一条已存记录回填指标卡。</summary>
    internal void SeedFromHistory(string? snapshotDirectory)
    {
        if (string.IsNullOrEmpty(snapshotDirectory))
            return;
        SnapshotManifest? manifest = SnapshotReader.Read(snapshotDirectory);
        if (manifest is null)
            return;
        LastCapture = SnapshotReader.FormatTime(snapshotDirectory, manifest, withSeconds: false);
        WindowCount = manifest.Windows.Count.ToString();
        ScreenshotCount = (manifest.Windows.Count(window => !string.IsNullOrEmpty(window.ScreenshotFile))
            + (string.IsNullOrEmpty(manifest.FullDesktopScreenshot) ? 0 : 1)).ToString();
        ExplorerTabCount = manifest.Windows.Sum(window => window.ExplorerTabs.Count).ToString();
    }

    public void FailCapture(string message)
    {
        State = CaptureState.Failed;
        StatusTitle = "上次记录失败";
        StatusDetail = message;
        ShowMessage("记录失败：" + message, InfoBarSeverity.Error);
    }

    public void SetPaused(bool paused, DateTimeOffset? nextCaptureAt)
    {
        IsPaused = paused;
        _nextCaptureAt = paused ? null : nextCaptureAt;
        State = paused ? CaptureState.Paused : CaptureState.Running;
        OnPropertyChanged(nameof(IsPaused));
        OnPropertyChanged(nameof(PauseLabel));
        OnPropertyChanged(nameof(PauseGlyph));
        OnPropertyChanged(nameof(CanCaptureNow));
        RefreshStatusText();
    }

    public void SetNextCapture(DateTimeOffset? nextCaptureAt)
    {
        _nextCaptureAt = nextCaptureAt;
        RefreshStatusText();
    }

    /// <summary>每秒调用一次，刷新“下次记录”的倒计时。</summary>
    public void Tick()
    {
        if (_state == CaptureState.Running && _nextCaptureAt is not null)
            RefreshStatusText();
    }

    public void RefreshStatusText()
    {
        switch (_state)
        {
            case CaptureState.Capturing:
            case CaptureState.Failed:
                return;
            case CaptureState.Paused:
                StatusTitle = "已暂停";
                StatusDetail = "定时记录已停止，随时可以继续";
                return;
        }

        StatusTitle = "记录中";
        string detail = $"每 {_settings.CaptureIntervalMinutes} 分钟自动保存";
        if (_nextCaptureAt is DateTimeOffset next)
        {
            TimeSpan remaining = next - DateTimeOffset.Now;
            detail += remaining <= TimeSpan.Zero
                ? "  ·  即将开始"
                : remaining.TotalMinutes >= 1
                    ? $"  ·  下次 {(int)remaining.TotalMinutes} 分 {remaining.Seconds:00} 秒后"
                    : $"  ·  下次 {remaining.Seconds} 秒后";
        }
        StatusDetail = detail;
    }

    /// <summary>写注册表失败后，把开关拨回真实状态且不再触发保存。</summary>
    public void ResetAutoStart(bool actual)
    {
        _loading = true;
        AutoStartEnabled = actual;
        _loading = false;
    }

    private static Brush ThemeBrush(string key)
    {
        return Application.Current.Resources.TryGetValue(key, out object value) && value is Brush brush
            ? brush
            : new SolidColorBrush(Microsoft.UI.Colors.Gray);
    }

    private bool SetField<T>(ref T field, T value, [CallerMemberName] string? propertyName = null)
    {
        if (EqualityComparer<T>.Default.Equals(field, value))
            return false;
        field = value;
        OnPropertyChanged(propertyName);
        return true;
    }

    private void OnPropertyChanged([CallerMemberName] string? propertyName = null)
    {
        PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(propertyName));
    }
}
