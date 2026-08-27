using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Media;
using System.Diagnostics;
using Windows.Graphics;
using Windows.UI;
using WindowChronicle.Localization;
using WindowChronicle.ViewModels;

namespace WindowChronicle;

/// <summary>
/// 记录浏览器。左边选记录、中间选窗口、右边上下放截图与结构化详情，
/// 取代了原先只能翻 windows.txt 原始文本的对话框。
/// </summary>
public sealed partial class PreviewWindow : Window
{
    internal PreviewWindow(IEnumerable<HistoryEntry> entries, bool recovery, string? initialDirectory)
    {
        ViewModel = new PreviewViewModel(entries, recovery, initialDirectory);

        InitializeComponent();
        RootGrid.DataContext = LocalizedStrings.Instance;
        Title = ViewModel.Title;
        SystemBackdrop = new MicaBackdrop();
        ExtendsContentIntoTitleBar = true;
        SetTitleBar(AppTitleBar);
        ConfigureWindowChrome();
        AppWindow.Resize(new SizeInt32(1280, 860));
    }

    public PreviewViewModel ViewModel { get; }

    /// <summary>x:Bind 函数绑定：没有截图时才显示占位文字。不能是 static，
    /// 否则生成的绑定代码会用实例引用调用它。</summary>
    public Visibility PlaceholderVisibility(bool hasImage) =>
        hasImage ? Visibility.Collapsed : Visibility.Visible;

    /// <summary>主窗口切换语言后调用，重建摘要与详情文案。</summary>
    internal void RefreshLanguage()
    {
        ViewModel.RefreshLocalizedText();
        Title = ViewModel.Title;
    }

    private void ConfigureWindowChrome()
    {
        if (!AppWindowTitleBar.IsCustomizationSupported())
            return;
        AppWindow.TitleBar.ButtonBackgroundColor = Colors.Transparent;
        AppWindow.TitleBar.ButtonInactiveBackgroundColor = Colors.Transparent;
        AppWindow.TitleBar.ButtonHoverBackgroundColor = Color.FromArgb(24, 128, 128, 128);
    }

    private void OpenFolderButton_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel.SelectedDirectory is { Length: > 0 } directory)
            ShellActions.OpenFolder(directory);
    }

    private void OpenImageButton_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel.CurrentImagePath is not { Length: > 0 } path)
            return;
        try
        {
            Process.Start(new ProcessStartInfo { FileName = path, UseShellExecute = true });
        }
        catch (Exception ex)
        {
            Log.Write("打开原图失败: " + path + " | " + ex.Message);
        }
    }
}
