using Microsoft.UI;
using Microsoft.UI.Text;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using System.Runtime.InteropServices;
using Windows.Graphics;
using Windows.UI;

namespace WindowChronicle;

public sealed partial class MainWindow : Window
{
    private readonly SessionStartInfo _session;
    private readonly bool _startMinimized;
    private readonly CaptureScheduler _scheduler;
    private readonly ChronicleSettings _settings;
    private readonly string _recordsRoot;
    private bool _loadingSettings = true;
    private string? _lastSnapshotPath;
    private nint _hWnd;
    private nint _previousWindowProc;
    private NativeMethods.WindowProc? _windowProc;
    private readonly InfoBar MessageInfoBar = new();
    private readonly TextBlock StatusText = new();
    private readonly TextBlock StatusDetailText = new();
    private readonly TextBlock LastCaptureText = new();
    private readonly TextBlock WindowCountText = new();
    private readonly TextBlock ScreenshotCountText = new();
    private readonly TextBlock ExplorerTabCountText = new();
    private readonly Microsoft.UI.Xaml.Shapes.Ellipse StatusDot = new();
    private readonly Button CaptureNowButton = new();
    private readonly Button PauseButton = new();
    private readonly ToggleSwitch AutoStartToggle = new();
    private readonly ToggleSwitch ShutdownProtectionToggle = new();
    private readonly NumberBox IntervalNumberBox = new();
    private readonly NumberBox RetentionNumberBox = new();
    private readonly TextBox RecordsPathTextBox = new();

    public MainWindow() : this(new SessionStartInfo(), false, AppPaths.Records, true)
    {
    }

    internal MainWindow(SessionStartInfo session, bool startMinimized, string? recordsRoot = null, bool startScheduler = true,
        bool? blockEndSessionOverride = null)
    {
        _session = session;
        _startMinimized = startMinimized;
        _lastSnapshotPath = session.LastSnapshotPath;
        _settings = SettingsStore.Load();
        if (blockEndSessionOverride.HasValue)
            _settings.BlockEndSession = blockEndSessionOverride.Value;
        _recordsRoot = recordsRoot ?? AppPaths.Records;

        InitializeComponent();
        Title = "窗口足迹";
        SystemBackdrop = new MicaBackdrop();
        BuildInterface();
        ConfigureWindowChrome();
        AppWindow.Resize(new SizeInt32(940, 700));
        RecordsPathTextBox.Text = _recordsRoot;
        AutoStartToggle.IsOn = StartupRegistration.IsEnabled();
        _loadingSettings = false;

        CaptureService service = new(_recordsRoot, recordsRoot is null);
        _scheduler = new CaptureScheduler(service, TimeSpan.FromMinutes(_settings.CaptureIntervalMinutes));
        _scheduler.CaptureStarted += OnCaptureStarted;
        _scheduler.CaptureCompleted += OnCaptureCompleted;
        _scheduler.CaptureFailed += OnCaptureFailed;

        RootGrid.Loaded += MainWindow_Loaded;
        Closed += MainWindow_Closed;
        HookWindowProcedure();
        ApplyShutdownProtection();
        if (startScheduler)
            _scheduler.Start();
        else
        {
            StatusText.Text = "预览";
            StatusDetailText.Text = $"每 {_settings.CaptureIntervalMinutes} 分钟";
        }
    }

    private void BuildInterface()
    {
        RootGrid.Background = ThemeBrush("ApplicationPageBackgroundThemeBrush", Color.FromArgb(255, 243, 243, 243));
        RootGrid.RowDefinitions.Add(new RowDefinition { Height = new GridLength(48) });
        RootGrid.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });

        Grid titleBar = BuildTitleBar();
        Grid.SetRow(titleBar, 0);
        RootGrid.Children.Add(titleBar);
        ExtendsContentIntoTitleBar = true;
        SetTitleBar(titleBar);

        StackPanel page = new()
        {
            Spacing = 14,
            Margin = new Thickness(30, 16, 30, 24),
            MaxWidth = 1100,
            HorizontalAlignment = HorizontalAlignment.Stretch
        };

        page.Children.Add(BuildControlCard());
        page.Children.Add(BuildMetricsGrid());
        page.Children.Add(BuildStorageCard());

        MessageInfoBar.IsClosable = true;
        MessageInfoBar.IsOpen = false;
        page.Children.Add(MessageInfoBar);

        TextBlock footer = new()
        {
            Text = "数据仅保存在本机",
            FontSize = 12,
            Opacity = 0.62,
            HorizontalAlignment = HorizontalAlignment.Center,
            TextAlignment = TextAlignment.Center,
            TextWrapping = TextWrapping.Wrap,
            Margin = new Thickness(0, 2, 0, 0)
        };
        page.Children.Add(footer);

        ScrollViewer scroll = new()
        {
            Content = page,
            HorizontalScrollMode = ScrollMode.Disabled,
            HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled,
            VerticalScrollBarVisibility = ScrollBarVisibility.Auto
        };
        Grid.SetRow(scroll, 1);
        RootGrid.Children.Add(scroll);
    }

    private Grid BuildTitleBar()
    {
        Grid titleBar = new()
        {
            Height = 48,
            Padding = new Thickness(16, 0, 150, 0),
            Background = new SolidColorBrush(Colors.Transparent)
        };
        titleBar.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        titleBar.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        titleBar.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        Border mark = new()
        {
            Width = 24,
            Height = 24,
            CornerRadius = new CornerRadius(7),
            Background = ThemeBrush("AccentFillColorDefaultBrush", Color.FromArgb(255, 0, 95, 184)),
            Child = new FontIcon
            {
                Glyph = "\uE722",
                FontSize = 12,
                Foreground = new SolidColorBrush(Colors.White)
            },
            VerticalAlignment = VerticalAlignment.Center
        };
        titleBar.Children.Add(mark);

        TextBlock name = new()
        {
            Text = "窗口足迹",
            FontSize = 13,
            FontWeight = FontWeights.SemiBold,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(10, 0, 0, 0)
        };
        Grid.SetColumn(name, 1);
        titleBar.Children.Add(name);

        Border edition = new()
        {
            CornerRadius = new CornerRadius(10),
            Background = ThemeBrush("ControlFillColorSecondaryBrush", Color.FromArgb(28, 128, 128, 128)),
            Padding = new Thickness(8, 2, 8, 2),
            Margin = new Thickness(9, 0, 0, 0),
            VerticalAlignment = VerticalAlignment.Center,
            Child = new TextBlock { Text = "WinUI", FontSize = 11, Opacity = 0.72 }
        };
        Grid.SetColumn(edition, 2);
        titleBar.Children.Add(edition);
        return titleBar;
    }

    private Grid BuildMetricsGrid()
    {
        Grid grid = new() { ColumnSpacing = 12 };
        for (int i = 0; i < 4; i++)
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });

        LastCaptureText.Text = "尚无";
        WindowCountText.Text = "—";
        ScreenshotCountText.Text = "—";
        ExplorerTabCountText.Text = "—";
        AddMetric(grid, 0, "\uE823", "最近记录", LastCaptureText, "启动后立即采集");
        AddMetric(grid, 1, "\uE737", "窗口", WindowCountText, "可见顶层窗口");
        AddMetric(grid, 2, "\uEB9F", "截图", ScreenshotCountText, "含一张全桌面");
        AddMetric(grid, 3, "\uE8B7", "资源管理器", ExplorerTabCountText, "所有 Tab 路径");
        return grid;
    }

    private void AddMetric(Grid grid, int column, string glyph, string label, TextBlock value, string detail)
    {
        StackPanel content = new() { Spacing = 7 };
        StackPanel heading = new() { Orientation = Orientation.Horizontal, Spacing = 7 };
        heading.Children.Add(new FontIcon
        {
            Glyph = glyph,
            FontSize = 13,
            Foreground = ThemeBrush("AccentTextFillColorPrimaryBrush", Color.FromArgb(255, 0, 95, 184))
        });
        heading.Children.Add(new TextBlock { Text = label, FontSize = 12, Opacity = 0.68 });
        content.Children.Add(heading);
        value.FontSize = 22;
        value.FontWeight = FontWeights.SemiBold;
        value.TextTrimming = TextTrimming.CharacterEllipsis;
        content.Children.Add(value);
        content.Children.Add(new TextBlock { Text = detail, FontSize = 11, Opacity = 0.52, TextTrimming = TextTrimming.CharacterEllipsis });

        Border card = Card(content, new Thickness(17, 15, 17, 15), 14);
        Grid.SetColumn(card, column);
        grid.Children.Add(card);
    }

    private Border BuildControlCard()
    {
        Grid grid = new() { ColumnSpacing = 18 };
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        StackPanel status = new() { Orientation = Orientation.Horizontal, Spacing = 10, VerticalAlignment = VerticalAlignment.Center };
        StatusDot.Width = 8;
        StatusDot.Height = 8;
        StatusDot.Fill = ThemeBrush("SystemFillColorSuccessBrush", Color.FromArgb(255, 16, 124, 16));
        StatusDot.VerticalAlignment = VerticalAlignment.Center;
        status.Children.Add(StatusDot);
        StackPanel statusCopy = new() { Spacing = 1 };
        StatusText.Text = "正在启动…";
        StatusText.FontSize = 15;
        StatusText.FontWeight = FontWeights.SemiBold;
        statusCopy.Children.Add(StatusText);
        StatusDetailText.Text = $"每 {_settings.CaptureIntervalMinutes} 分钟";
        StatusDetailText.FontSize = 12;
        StatusDetailText.Opacity = 0.60;
        statusCopy.Children.Add(StatusDetailText);
        status.Children.Add(statusCopy);
        grid.Children.Add(status);

        StackPanel actions = new() { Orientation = Orientation.Horizontal, Spacing = 8, VerticalAlignment = VerticalAlignment.Center };
        CaptureNowButton.Content = ButtonContent("\uE722", "立即记录");
        CaptureNowButton.MinWidth = 128;
        CaptureNowButton.Height = 40;
        CaptureNowButton.Style = ThemeStyle("AccentButtonStyle");
        CaptureNowButton.Click += CaptureNowButton_Click;
        AutomationProperties.SetName(CaptureNowButton, "立即记录当前桌面与窗口");
        PauseButton.Content = ButtonContent("\uE769", "暂停");
        PauseButton.MinWidth = 96;
        PauseButton.Height = 40;
        PauseButton.Click += PauseButton_Click;
        actions.Children.Add(CaptureNowButton);
        actions.Children.Add(PauseButton);
        Grid.SetColumn(actions, 1);
        grid.Children.Add(actions);

        return Card(grid, new Thickness(22, 18, 22, 18), 16);
    }

    private Border BuildStorageCard()
    {
        StackPanel body = new() { Spacing = 15 };
        Grid header = new() { ColumnSpacing = 16 };
        header.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        header.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        header.Children.Add(new TextBlock
        {
            Text = "设置",
            FontSize = 16,
            FontWeight = FontWeights.SemiBold,
            VerticalAlignment = VerticalAlignment.Center
        });
        AutoStartToggle.Header = "登录后自动启动";
        AutoStartToggle.OnContent = "开";
        AutoStartToggle.OffContent = "关";
        AutoStartToggle.Toggled += AutoStartToggle_Toggled;
        AutoStartToggle.VerticalAlignment = VerticalAlignment.Center;
        Grid.SetColumn(AutoStartToggle, 1);
        header.Children.Add(AutoStartToggle);
        body.Children.Add(header);

        Grid settingsRow = new() { ColumnSpacing = 14 };
        settingsRow.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        settingsRow.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        settingsRow.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1.35, GridUnitType.Star) });

        IntervalNumberBox.Header = "记录频率（分钟）";
        IntervalNumberBox.Minimum = 1;
        IntervalNumberBox.Maximum = 1440;
        IntervalNumberBox.Value = _settings.CaptureIntervalMinutes;
        IntervalNumberBox.SpinButtonPlacementMode = NumberBoxSpinButtonPlacementMode.Compact;
        IntervalNumberBox.ValueChanged += IntervalNumberBox_ValueChanged;
        settingsRow.Children.Add(IntervalNumberBox);

        RetentionNumberBox.Header = "历史保留（天；0=永久）";
        RetentionNumberBox.Minimum = 0;
        RetentionNumberBox.Maximum = 3650;
        RetentionNumberBox.Value = _settings.RetentionDays;
        RetentionNumberBox.SpinButtonPlacementMode = NumberBoxSpinButtonPlacementMode.Compact;
        RetentionNumberBox.ValueChanged += RetentionNumberBox_ValueChanged;
        Grid.SetColumn(RetentionNumberBox, 1);
        settingsRow.Children.Add(RetentionNumberBox);

        ShutdownProtectionToggle.Header = "阻止关机 / 重启 / 注销";
        ShutdownProtectionToggle.IsOn = _settings.BlockEndSession;
        ShutdownProtectionToggle.OnContent = "开";
        ShutdownProtectionToggle.OffContent = "关";
        ShutdownProtectionToggle.Toggled += ShutdownProtectionToggle_Toggled;
        ShutdownProtectionToggle.VerticalAlignment = VerticalAlignment.Bottom;
        Grid.SetColumn(ShutdownProtectionToggle, 2);
        settingsRow.Children.Add(ShutdownProtectionToggle);
        body.Children.Add(settingsRow);

        Grid pathRow = new() { ColumnSpacing = 8 };
        pathRow.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        pathRow.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        pathRow.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        RecordsPathTextBox.Header = "记录保存位置";
        RecordsPathTextBox.IsReadOnly = true;
        RecordsPathTextBox.TextWrapping = TextWrapping.NoWrap;
        pathRow.Children.Add(RecordsPathTextBox);
        Button openRecords = new() { Content = ButtonContent("\uE8B7", "打开目录"), Height = 38, Margin = new Thickness(0, 24, 0, 0) };
        openRecords.Click += OpenRecordsButton_Click;
        Grid.SetColumn(openRecords, 1);
        pathRow.Children.Add(openRecords);
        Button preview = new() { Content = ButtonContent("\uE890", "预览记录"), Height = 38, Margin = new Thickness(0, 24, 0, 0) };
        preview.Click += PreviewButton_Click;
        Grid.SetColumn(preview, 2);
        pathRow.Children.Add(preview);
        body.Children.Add(pathRow);

        return Card(body, new Thickness(22, 19, 22, 20), 16);
    }

    private static StackPanel ButtonContent(string glyph, string text)
    {
        StackPanel panel = new() { Orientation = Orientation.Horizontal, Spacing = 8 };
        panel.Children.Add(new FontIcon { Glyph = glyph, FontSize = 14 });
        panel.Children.Add(new TextBlock { Text = text, VerticalAlignment = VerticalAlignment.Center });
        return panel;
    }

    private static Border Card(UIElement content, Thickness padding, double radius) => new()
    {
        Background = ThemeBrush("CardBackgroundFillColorDefaultBrush", Color.FromArgb(230, 255, 255, 255)),
        BorderBrush = ThemeBrush("CardStrokeColorDefaultBrush", Color.FromArgb(35, 0, 0, 0)),
        BorderThickness = new Thickness(1),
        CornerRadius = new CornerRadius(radius),
        Padding = padding,
        Child = content
    };

    private static Brush ThemeBrush(string key, Color fallback)
    {
        if (Application.Current.Resources.TryGetValue(key, out object value) && value is Brush brush)
            return brush;
        return new SolidColorBrush(fallback);
    }

    private static Style? ThemeStyle(string key)
    {
        return Application.Current.Resources.TryGetValue(key, out object value) ? value as Style : null;
    }

    private void ConfigureWindowChrome()
    {
        if (!AppWindowTitleBar.IsCustomizationSupported())
            return;
        AppWindow.TitleBar.ButtonBackgroundColor = Colors.Transparent;
        AppWindow.TitleBar.ButtonInactiveBackgroundColor = Colors.Transparent;
        AppWindow.TitleBar.ButtonHoverBackgroundColor = Color.FromArgb(24, 128, 128, 128);
    }

    private async void MainWindow_Loaded(object sender, RoutedEventArgs e)
    {
        if (_session.PreviousRunWasUnclean)
        {
            await ShowRecordPreviewAsync(true, _lastSnapshotPath);
            return;
        }

        if (_startMinimized && AppWindow.Presenter is OverlappedPresenter presenter)
            presenter.Minimize();
    }

    private async Task ShowRecordPreviewAsync(bool recovery, string? initialPath)
    {
        List<HistoryEntry> entries = HistoryManager.ListSnapshots(_recordsRoot);
        if (!string.IsNullOrWhiteSpace(initialPath) && Directory.Exists(initialPath) &&
            entries.All(entry => !string.Equals(entry.DirectoryPath, initialPath, StringComparison.OrdinalIgnoreCase)))
        {
            entries.Insert(0, new HistoryEntry
            {
                DirectoryPath = initialPath,
                DisplayName = Path.GetFileName(Path.GetDirectoryName(initialPath)) + "  " + Path.GetFileName(initialPath)
            });
        }
        if (entries.Count == 0)
        {
            ShowMessage(recovery ? "检测到异常中断，但还没有可预览的记录。" : "还没有可预览的记录。",
                recovery ? InfoBarSeverity.Warning : InfoBarSeverity.Informational);
            return;
        }

        ComboBox selector = new()
        {
            ItemsSource = entries,
            DisplayMemberPath = nameof(HistoryEntry.DisplayName),
            HorizontalAlignment = HorizontalAlignment.Stretch
        };
        Microsoft.UI.Xaml.Controls.Image previewImage = new()
        {
            Height = 260,
            Stretch = Stretch.Uniform,
            HorizontalAlignment = HorizontalAlignment.Stretch
        };
        TextBox summary = new()
        {
            Height = 145,
            IsReadOnly = true,
            AcceptsReturn = true,
            TextWrapping = TextWrapping.NoWrap,
            FontFamily = new FontFamily("Consolas"),
            FontSize = 12
        };

        void LoadEntry(HistoryEntry entry)
        {
            string desktop = Path.Combine(entry.DirectoryPath, "desktop-full.jpg");
            previewImage.Source = File.Exists(desktop)
                ? new BitmapImage(new Uri(desktop)) { DecodePixelWidth = 760, CreateOptions = BitmapCreateOptions.IgnoreImageCache }
                : null;
            string text = Path.Combine(entry.DirectoryPath, "windows.txt");
            summary.Text = File.Exists(text) ? File.ReadAllText(text) : "没有文字摘要。";
        }

        selector.SelectionChanged += (_, _) =>
        {
            if (selector.SelectedItem is HistoryEntry selected)
                LoadEntry(selected);
        };
        int selectedIndex = 0;
        if (!string.IsNullOrWhiteSpace(initialPath))
        {
            int match = entries.FindIndex(entry => string.Equals(entry.DirectoryPath, initialPath,
                StringComparison.OrdinalIgnoreCase));
            if (match >= 0)
                selectedIndex = match;
        }
        selector.SelectedIndex = selectedIndex;

        StackPanel content = new() { Width = 740, Spacing = 10 };
        if (recovery)
        {
            content.Children.Add(new InfoBar
            {
                IsOpen = true,
                IsClosable = false,
                Severity = InfoBarSeverity.Warning,
                Title = "上次运行异常中断"
            });
        }
        content.Children.Add(selector);
        content.Children.Add(previewImage);
        content.Children.Add(summary);

        ContentDialog dialog = new()
        {
            XamlRoot = RootGrid.XamlRoot,
            Title = recovery ? "异常恢复" : "预览记录",
            Content = content,
            PrimaryButtonText = "打开目录",
            CloseButtonText = "关闭",
            DefaultButton = ContentDialogButton.Close
        };
        ContentDialogResult result = await dialog.ShowAsync();
        if (result == ContentDialogResult.Primary && selector.SelectedItem is HistoryEntry selectedEntry)
            ShellActions.OpenFolder(selectedEntry.DirectoryPath);
    }

    private void CaptureNowButton_Click(object sender, RoutedEventArgs e)
    {
        _scheduler.RequestCaptureNow();
        ShowMessage("已请求立即记录。", InfoBarSeverity.Informational);
    }

    private void PauseButton_Click(object sender, RoutedEventArgs e)
    {
        if (_scheduler.IsPaused)
        {
            _scheduler.Resume();
            PauseButton.Content = ButtonContent("\uE769", "暂停");
            StatusText.Text = "记录中";
            StatusDetailText.Text = $"每 {_settings.CaptureIntervalMinutes} 分钟";
            StatusDot.Fill = ThemeBrush("SystemFillColorSuccessBrush", Color.FromArgb(255, 16, 124, 16));
        }
        else
        {
            _scheduler.Pause();
            PauseButton.Content = ButtonContent("\uE768", "继续");
            StatusText.Text = "已暂停";
            StatusDetailText.Text = "定时记录已停止";
            StatusDot.Fill = ThemeBrush("SystemFillColorCautionBrush", Color.FromArgb(255, 157, 93, 0));
        }
    }

    private void OpenRecordsButton_Click(object sender, RoutedEventArgs e) => ShellActions.OpenFolder(_recordsRoot);

    private async void PreviewButton_Click(object sender, RoutedEventArgs e) =>
        await ShowRecordPreviewAsync(false, _lastSnapshotPath);

    private void AutoStartToggle_Toggled(object sender, RoutedEventArgs e)
    {
        if (_loadingSettings)
            return;
        try
        {
            StartupRegistration.SetEnabled(AutoStartToggle.IsOn);
            ShowMessage(AutoStartToggle.IsOn ? "已启用登录后自动启动。" : "已禁用登录后自动启动。",
                InfoBarSeverity.Success);
        }
        catch (Exception ex)
        {
            Log.Write("修改自启动设置失败: " + ex);
            _loadingSettings = true;
            AutoStartToggle.IsOn = StartupRegistration.IsEnabled();
            _loadingSettings = false;
            ShowMessage("修改自启动失败：" + ex.Message, InfoBarSeverity.Error);
        }
    }

    private void IntervalNumberBox_ValueChanged(NumberBox sender, NumberBoxValueChangedEventArgs args)
    {
        if (_loadingSettings || double.IsNaN(args.NewValue))
            return;
        int minutes = Math.Clamp((int)Math.Round(args.NewValue), 1, 1440);
        _settings.CaptureIntervalMinutes = minutes;
        SettingsStore.SaveInterval(minutes);
        _scheduler.SetInterval(TimeSpan.FromMinutes(minutes));
        if (!_scheduler.IsPaused)
            StatusDetailText.Text = $"每 {minutes} 分钟";
    }

    private void RetentionNumberBox_ValueChanged(NumberBox sender, NumberBoxValueChangedEventArgs args)
    {
        if (_loadingSettings || double.IsNaN(args.NewValue))
            return;
        int days = Math.Clamp((int)Math.Round(args.NewValue), 0, 3650);
        _settings.RetentionDays = days;
        SettingsStore.SaveRetention(days);
        ShowMessage(days == 0 ? "已关闭历史自动清理。" : $"将保留最近 {days} 天记录；下次记录后清理。",
            InfoBarSeverity.Informational);
    }

    private void ShutdownProtectionToggle_Toggled(object sender, RoutedEventArgs e)
    {
        if (_loadingSettings)
            return;
        _settings.BlockEndSession = ShutdownProtectionToggle.IsOn;
        SettingsStore.SaveBlockEndSession(_settings.BlockEndSession);
        ApplyShutdownProtection();
        ShowMessage(_settings.BlockEndSession
                ? "已阻止普通关机、重启和注销；系统仍可强制结束应用。"
                : "已允许关机、重启和注销。",
            _settings.BlockEndSession ? InfoBarSeverity.Warning : InfoBarSeverity.Success);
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
        DispatcherQueue.TryEnqueue(() =>
        {
            StatusText.Text = "正在记录";
            StatusDetailText.Text = "采集中…";
            StatusDot.Fill = ThemeBrush("AccentFillColorDefaultBrush", Color.FromArgb(255, 0, 95, 184));
            CaptureNowButton.IsEnabled = false;
        });
    }

    private void OnCaptureCompleted(CaptureResult result)
    {
        DispatcherQueue.TryEnqueue(() =>
        {
            _lastSnapshotPath = result.DirectoryPath;
            LastCaptureText.Text = DateTime.Now.ToString("HH:mm:ss");
            WindowCountText.Text = result.WindowCount.ToString();
            ScreenshotCountText.Text = result.ScreenshotCount.ToString();
            ExplorerTabCountText.Text = result.ExplorerTabCount.ToString();
            StatusText.Text = _scheduler.IsPaused ? "已暂停" : "记录中";
            StatusDetailText.Text = _scheduler.IsPaused ? "定时记录已停止" : $"每 {_settings.CaptureIntervalMinutes} 分钟";
            StatusDot.Fill = ThemeBrush(_scheduler.IsPaused ? "SystemFillColorCautionBrush" : "SystemFillColorSuccessBrush",
                _scheduler.IsPaused ? Color.FromArgb(255, 157, 93, 0) : Color.FromArgb(255, 16, 124, 16));
            CaptureNowButton.IsEnabled = true;
            if (result.Warnings.Count > 0)
                ShowMessage(string.Join("；", result.Warnings), InfoBarSeverity.Warning);
        });
    }

    private void OnCaptureFailed(Exception exception)
    {
        DispatcherQueue.TryEnqueue(() =>
        {
            StatusText.Text = _scheduler.IsPaused ? "已暂停" : "记录遇到问题";
            StatusDetailText.Text = "上次记录失败";
            StatusDot.Fill = ThemeBrush("SystemFillColorCriticalBrush", Color.FromArgb(255, 196, 43, 28));
            CaptureNowButton.IsEnabled = true;
            ShowMessage("记录失败：" + exception.Message, InfoBarSeverity.Error);
        });
    }

    private void ShowMessage(string message, InfoBarSeverity severity)
    {
        MessageInfoBar.Message = message;
        MessageInfoBar.Severity = severity;
        MessageInfoBar.IsOpen = true;
    }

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
        _scheduler.Dispose();
        if (_hWnd != 0)
            NativeMethods.ShutdownBlockReasonDestroy(_hWnd);
        CrashState.MarkCleanExit();
        if (_hWnd != 0 && _previousWindowProc != 0)
            NativeMethods.SetWindowLongPtr(_hWnd, NativeMethods.GwlWndProc, _previousWindowProc);
    }
}
