using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using System.Collections.ObjectModel;
using System.ComponentModel;
using System.Runtime.CompilerServices;
using WindowChronicle.Localization;

namespace WindowChronicle.ViewModels;

public sealed class RecordListItem
{
    public required string DirectoryPath { get; init; }
    public required string TimeText { get; init; }
    public required string DayText { get; init; }
}

public sealed class WindowListItem
{
    /// <summary>manifest 中的下标；-1 表示“全桌面”这一条。</summary>
    public required int Index { get; init; }
    public required string Glyph { get; init; }
    public required string Primary { get; init; }
    public required string Secondary { get; init; }
}

public sealed class DetailField
{
    public required string Label { get; init; }
    public required string Value { get; init; }
    public bool Emphasis { get; init; }
}

/// <summary>
/// 记录浏览器：左边选记录，中间选窗口，右边看截图与结构化详情。
/// </summary>
public sealed class PreviewViewModel : INotifyPropertyChanged
{
    private SnapshotManifest? _manifest;
    private RecordListItem? _selectedRecord;
    private WindowListItem? _selectedWindow;
    private ImageSource? _previewImage;
    private string _summary = "";
    private string _imageCaption = "";
    private string? _currentImagePath;

    internal PreviewViewModel(IEnumerable<HistoryEntry> entries, bool recovery, string? initialDirectory)
    {
        IsRecovery = recovery;
        foreach (HistoryEntry entry in entries)
        {
            Records.Add(new RecordListItem
            {
                DirectoryPath = entry.DirectoryPath,
                TimeText = SnapshotReader.FormatTime(entry.DirectoryPath, null, withSeconds: true),
                DayText = SnapshotReader.DayOf(entry.DirectoryPath)
            });
        }

        RecordListItem? initial = null;
        if (!string.IsNullOrWhiteSpace(initialDirectory))
            initial = Records.FirstOrDefault(record => string.Equals(record.DirectoryPath, initialDirectory,
                StringComparison.OrdinalIgnoreCase));
        SelectedRecord = initial ?? Records.FirstOrDefault();
    }

    public event PropertyChangedEventHandler? PropertyChanged;

    private static string L(string key) => LocalizedStrings.Get(key);

    /// <summary>语言切换后重新生成已经拼好的摘要与详情。</summary>
    public void RefreshLocalizedText()
    {
        OnPropertyChanged(nameof(Title));
        RecordListItem? record = _selectedRecord;
        WindowListItem? window = _selectedWindow;
        if (record is null)
            return;
        LoadRecord(record.DirectoryPath);
        if (window is not null)
        {
            WindowListItem? same = Windows.FirstOrDefault(item => item.Index == window.Index);
            if (same is not null)
                SelectedWindow = same;
        }
    }

    public bool IsRecovery { get; }

    public string Title => LocalizedStrings.Get(IsRecovery ? "RecoveryTitle" : "PreviewTitle");

    public ObservableCollection<RecordListItem> Records { get; } = new();

    public ObservableCollection<WindowListItem> Windows { get; } = new();

    public ObservableCollection<DetailField> Details { get; } = new();

    public RecordListItem? SelectedRecord
    {
        get => _selectedRecord;
        set
        {
            if (!SetField(ref _selectedRecord, value) || value is null)
                return;
            LoadRecord(value.DirectoryPath);
        }
    }

    public WindowListItem? SelectedWindow
    {
        get => _selectedWindow;
        set
        {
            if (!SetField(ref _selectedWindow, value) || value is null)
                return;
            LoadWindow(value);
        }
    }

    public ImageSource? PreviewImage
    {
        get => _previewImage;
        private set
        {
            if (!SetField(ref _previewImage, value))
                return;
            OnPropertyChanged(nameof(HasImage));
        }
    }

    public bool HasImage => _previewImage is not null;

    public string Summary
    {
        get => _summary;
        private set => SetField(ref _summary, value);
    }

    public string ImageCaption
    {
        get => _imageCaption;
        private set => SetField(ref _imageCaption, value);
    }

    public string? SelectedDirectory => _selectedRecord?.DirectoryPath;

    public string? CurrentImagePath
    {
        get => _currentImagePath;
        private set
        {
            if (!SetField(ref _currentImagePath, value))
                return;
            OnPropertyChanged(nameof(CanOpenImage));
        }
    }

    public bool CanOpenImage => !string.IsNullOrEmpty(_currentImagePath);

    private void LoadRecord(string directory)
    {
        _manifest = SnapshotReader.Read(directory);
        Windows.Clear();
        Windows.Add(new WindowListItem
        {
            Index = -1,
            Glyph = "\uEB9F",
            Primary = L("ItemFullDesktop"),
            Secondary = L("ItemFullDesktopHint")
        });

        if (_manifest is not null)
        {
            for (int index = 0; index < _manifest.Windows.Count; index++)
            {
                WindowRecord window = _manifest.Windows[index];
                Windows.Add(new WindowListItem
                {
                    Index = index,
                    Glyph = window.ExplorerTabs.Count > 0 ? "\uE8B7" : "\uE737",
                    Primary = string.IsNullOrWhiteSpace(window.ProcessName) ? L("ValueUnknownProcess") : window.ProcessName,
                    Secondary = CollapseWhitespace(window.Title) is { Length: > 0 } title ? title : L("ValueNoTitle")
                });
            }
        }

        int windowCount = _manifest?.Windows.Count ?? 0;
        int tabCount = _manifest?.Windows.Sum(window => window.ExplorerTabs.Count) ?? 0;
        string stamp = SnapshotReader.FormatTimestamp(_manifest?.CapturedAtLocal);
        if (string.IsNullOrEmpty(stamp))
            stamp = SnapshotReader.DayOf(directory) + " " + SnapshotReader.FormatTime(directory, null, true);
        Summary = stamp + "    ·    " + LocalizedStrings.Format("SummaryWindows", windowCount)
            + "    ·    " + LocalizedStrings.Format("SummaryTabs", tabCount);

        OnPropertyChanged(nameof(SelectedDirectory));
        SelectedWindow = Windows[0];
    }

    private void LoadWindow(WindowListItem item)
    {
        string? directory = SelectedDirectory;
        Details.Clear();
        if (directory is null)
            return;

        if (item.Index < 0 || _manifest is null || item.Index >= _manifest.Windows.Count)
        {
            ImageCaption = L("ItemFullDesktop");
            SetImage(SnapshotReader.ResolveImage(directory, _manifest?.FullDesktopScreenshot));

            int screenshots = (_manifest?.Windows.Count(window => !string.IsNullOrEmpty(window.ScreenshotFile)) ?? 0)
                + (string.IsNullOrEmpty(_manifest?.FullDesktopScreenshot) ? 0 : 1);
            Details.Add(new DetailField
            {
                Label = L("FieldCapturedAt"),
                Value = SnapshotReader.FormatTimestamp(_manifest?.CapturedAtLocal) is { Length: > 0 } time
                    ? time
                    : L("ValueUnknown"),
                Emphasis = true
            });
            Details.Add(new DetailField { Label = L("FieldWindows"), Value = (_manifest?.Windows.Count ?? 0).ToString() });
            Details.Add(new DetailField { Label = L("FieldScreenshots"), Value = screenshots.ToString() });
            Details.Add(new DetailField
            {
                Label = L("FieldTabs"),
                Value = (_manifest?.Windows.Sum(window => window.ExplorerTabs.Count) ?? 0).ToString()
            });
            Details.Add(new DetailField { Label = L("FieldDirectory"), Value = directory });
            return;
        }

        WindowRecord record = _manifest.Windows[item.Index];
        // 窗口标题常常是长路径，截图标题里用“进程 · 标题”更好辨认。
        ImageCaption = record.ProcessName + "  ·  " +
            (CollapseWhitespace(record.Title) is { Length: > 0 } title ? title : L("ValueNoTitle"));
        SetImage(SnapshotReader.ResolveImage(directory, record.ScreenshotFile));

        Details.Add(new DetailField
        {
            Label = L("FieldTitle"),
            Value = string.IsNullOrWhiteSpace(record.Title) ? L("ValueNoTitle") : record.Title,
            Emphasis = true
        });
        Details.Add(new DetailField
        {
            Label = L("FieldProcess"),
            Value = $"{record.ProcessName}    PID {record.ProcessId}"
        });
        Details.Add(new DetailField
        {
            Label = L("FieldCommandLine"),
            Value = string.IsNullOrWhiteSpace(record.ProcessCommandLine) ? L("ValueUnreadable") : record.ProcessCommandLine
        });
        Details.Add(new DetailField { Label = L("FieldWindowClass"), Value = record.WindowClass });
        Details.Add(new DetailField
        {
            Label = L("FieldGeometry"),
            Value = $"{record.Bounds.Width} × {record.Bounds.Height}    {L("GeometryAt")} "
                + $"{record.Bounds.X}, {record.Bounds.Y}"
                + (record.IsMinimized ? "    " + L("ValueMinimized") : "")
        });
        Details.Add(new DetailField
        {
            Label = L("FieldScreenshotStatus"),
            Value = string.IsNullOrWhiteSpace(record.ScreenshotStatus) ? L("ValueUnknown") : record.ScreenshotStatus
        });

        if (record.ExplorerTabs.Count > 0)
        {
            Details.Add(new DetailField
            {
                Label = L("FieldTabs"),
                Value = string.Join(Environment.NewLine, record.ExplorerTabs.Select(tab =>
                    (tab.IsSelected ? "● " : "○ ")
                    + (string.IsNullOrWhiteSpace(tab.DisplayName) ? L("ValueUnnamed") : tab.DisplayName)
                    + Environment.NewLine + "    "
                    + (string.IsNullOrWhiteSpace(tab.Location) ? L("ValuePathUnreadable") : tab.Location)))
            });
        }
    }

    private void SetImage(string? path)
    {
        CurrentImagePath = path;
        if (path is null)
        {
            PreviewImage = null;
            return;
        }
        // IgnoreImageCache：同名文件在不同记录里内容不同，缓存会串图。
        PreviewImage = new BitmapImage(new Uri(path))
        {
            DecodePixelWidth = 1400,
            CreateOptions = BitmapCreateOptions.IgnoreImageCache
        };
    }

    private static string CollapseWhitespace(string? value)
    {
        if (string.IsNullOrWhiteSpace(value))
            return "";
        return string.Join(' ', value.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries));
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
