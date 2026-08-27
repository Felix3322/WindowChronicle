using System.ComponentModel;
using System.Globalization;

namespace WindowChronicle.Localization;

public enum AppLanguage
{
    Auto = 0,
    English = 1,
    Chinese = 2
}

/// <summary>
/// 界面词条。XAML 通过 <c>{Binding [Key]}</c> 取值，切换语言时对 "Item[]"
/// 发一次变更通知即可让全部绑定重新求值，不需要重启窗口。
/// 新增语言只要在表里补一列，键名与 Lite 版的 Str 枚举保持一致。
/// </summary>
public sealed class LocalizedStrings : INotifyPropertyChanged
{
    public static LocalizedStrings Instance { get; } = new();

    private static readonly Dictionary<string, (string En, string Zh)> Table = new()
    {
        ["AppName"] = ("Window Chronicle", "窗口足迹"),
        ["AppSubtitle"] = ("Local work-session recorder", "本机工作现场定时记录器"),

        ["StatusRecording"] = ("Recording", "记录中"),
        ["StatusCapturing"] = ("Capturing", "正在记录"),
        ["StatusPaused"] = ("Paused", "已暂停"),
        ["StatusFailed"] = ("Last capture failed", "上次记录失败"),
        ["StatusPreview"] = ("Preview mode", "预览模式"),
        ["DetailCapturing"] = ("Saving the desktop, windows and Explorer tabs",
                               "正在保存当前桌面、窗口与资源管理器标签"),
        ["DetailPaused"] = ("Scheduled capture stopped; resume any time", "定时记录已停止，随时可以继续"),
        ["DetailPreview"] = ("This instance is only for previewing the interface; nothing is being recorded",
                             "此实例只用于界面预览，未启动定时记录"),
        ["DetailEveryMinutes"] = ("Every {0} minutes", "每 {0} 分钟自动保存"),
        ["DetailNextIn"] = ("  ·  next in {0}", "  ·  下次 {0}"),
        ["CountdownMinutes"] = ("{0} min {1:00} s", "{0} 分 {1:00} 秒后"),
        ["CountdownSeconds"] = ("{0} s", "{0} 秒后"),
        ["CountdownSoon"] = ("starting now", "即将开始"),

        ["ButtonCaptureNow"] = ("Capture now", "立即记录"),
        ["ButtonPause"] = ("Pause", "暂停"),
        ["ButtonResume"] = ("Resume", "继续"),
        ["ButtonOpenFolder"] = ("Open folder", "打开目录"),
        ["ButtonBrowse"] = ("Browse records", "浏览记录"),
        ["ButtonViewOriginal"] = ("View original", "查看原图"),

        ["MetricLastCapture"] = ("Last capture", "最近记录"),
        ["MetricWindows"] = ("Windows", "窗口"),
        ["MetricScreenshots"] = ("Screenshots", "截图"),
        ["MetricTabs"] = ("Explorer tabs", "Explorer Tab"),
        ["MetricHintLocalTime"] = ("Local time", "本机时间"),
        ["MetricHintTopLevel"] = ("Visible top-level windows", "可见顶层窗口"),
        ["MetricHintDesktop"] = ("Includes one full desktop", "含一张全桌面"),
        ["MetricHintTabPaths"] = ("All tab paths", "所有标签路径"),
        ["MetricNone"] = ("None", "尚无"),

        ["SectionSettings"] = ("Capture settings", "记录设置"),
        ["RowIntervalTitle"] = ("Capture interval", "记录频率"),
        ["RowIntervalSubtitle"] = ("How often the current work session is saved", "每隔多久保存一次当前工作现场"),
        ["UnitMinutes"] = ("minutes", "分钟"),
        ["RowRetentionTitle"] = ("Automatic cleanup", "自动清理"),
        ["RowRetentionSubtitle"] = ("Records past the retention period are deleted after the next capture; 0 keeps everything",
                                    "超出保留期的记录会在下次记录后删除，0 表示永久保留"),
        ["UnitDays"] = ("days", "天"),
        ["RowStartupTitle"] = ("Start when you sign in", "登录后自动启动"),
        ["RowStartupSubtitle"] = ("Keep recording in the background after Windows sign-in",
                                  "开机登录 Windows 后在后台继续记录"),
        ["RowTrayTitle"] = ("Close to the notification area", "关闭时最小化到托盘"),
        ["RowTraySubtitle"] = ("Closing the window keeps recording in the background instead of exiting",
                               "关闭窗口后继续在后台记录，而不是退出程序"),
        ["RowBlockTitle"] = ("Block shutdown, restart and sign-out", "阻止关机、重启和注销"),
        ["RowBlockSubtitle"] = ("Only ordinary end-session requests can be refused; a forced shutdown still proceeds",
                                "只能拒绝普通的会话结束请求，无法阻止强制关机"),
        ["LanguageAuto"] = ("System", "跟随系统"),
        ["LanguageEnglish"] = ("English", "English"),
        ["LanguageChinese"] = ("简体中文", "简体中文"),

        ["SectionStorage"] = ("Where records are saved", "记录保存位置"),
        ["StorageNote"] = ("Screenshots and structured data are written to this computer only and are never uploaded.",
                           "所有截图与结构化数据只写入本机，不会上传任何位置。"),
        ["FooterFiles"] = ("Each record contains desktop-full.jpg, snapshot.json, windows.txt and one screenshot per window.",
                           "每次记录包含 desktop-full.jpg、snapshot.json、windows.txt 与逐窗口截图。"),

        ["PreviewTitle"] = ("Record browser", "记录浏览器"),
        ["RecoveryTitle"] = ("Restore work session", "恢复工作现场"),
        ["RecoveryHeading"] = ("The previous run did not exit cleanly", "上次运行未正常结束"),
        ["RecoveryNotice"] = ("Below is the last work session saved before it stopped.",
                              "下面是崩溃前最后保存的工作现场。"),
        ["PaneRecords"] = ("Records", "记录"),
        ["PaneWindows"] = ("Windows", "窗口"),
        ["PaneDetails"] = ("Details", "详情"),
        ["ItemFullDesktop"] = ("Full desktop", "全桌面"),
        ["ItemFullDesktopHint"] = ("Complete virtual desktop screenshot", "完整虚拟桌面截图"),
        ["NoScreenshot"] = ("No screenshot for this item", "该条目没有可用截图"),
        ["SummaryWindows"] = ("{0} windows", "{0} 个窗口"),
        ["SummaryTabs"] = ("{0} Explorer tabs", "{0} 个 Explorer Tab"),

        ["FieldCapturedAt"] = ("Captured at", "记录时间"),
        ["FieldWindows"] = ("Windows", "窗口"),
        ["FieldScreenshots"] = ("Screenshots", "截图"),
        ["FieldTabs"] = ("Explorer tabs", "Explorer Tab"),
        ["FieldDirectory"] = ("Directory", "目录"),
        ["FieldTitle"] = ("Title", "标题"),
        ["FieldProcess"] = ("Process", "进程"),
        ["FieldCommandLine"] = ("Command line", "命令行"),
        ["FieldWindowClass"] = ("Window class", "窗口类"),
        ["FieldGeometry"] = ("Position and size", "位置与尺寸"),
        ["FieldScreenshotStatus"] = ("Screenshot status", "截图状态"),
        ["GeometryAt"] = ("at", "位于"),
        ["ValueUnknown"] = ("Unknown", "未知"),
        ["ValueNoTitle"] = ("(no title)", "（无标题）"),
        ["ValueUnreadable"] = ("Not readable", "不可读取"),
        ["ValueUnnamed"] = ("Unnamed", "未命名"),
        ["ValuePathUnreadable"] = ("Path not readable", "路径不可读取"),
        ["ValueMinimized"] = ("minimized", "已最小化"),
        ["ValueUnknownProcess"] = ("Unknown process", "未知进程"),

        ["TrayShow"] = ("Open Window Chronicle", "打开窗口足迹"),
        ["TrayCaptureNow"] = ("Capture now", "立即记录"),
        ["TrayExit"] = ("Exit", "退出"),

        ["MessageCaptureRequested"] = ("Capture requested.", "已请求立即记录。"),
        ["MessageRetentionOff"] = ("Automatic cleanup is off; records are kept indefinitely.",
                                   "已关闭历史自动清理，记录会一直保留。"),
        ["MessageRetentionOn"] = ("Keeping the last {0} days; cleanup runs after the next capture.",
                                  "将保留最近 {0} 天记录，下次记录完成后清理。"),
        ["MessageAutoStartOn"] = ("Start at sign-in enabled.", "已启用登录后自动启动。"),
        ["MessageAutoStartOff"] = ("Start at sign-in disabled.", "已关闭登录后自动启动。"),
        ["MessageAutoStartFailed"] = ("Could not change the start-at-sign-in setting: {0}",
                                      "修改自启动失败：{0}"),
        ["MessageBlockOn"] = ("Ordinary shutdown, restart and sign-out are now refused; the system can still force-close the app.",
                              "已阻止普通的关机、重启和注销；系统仍可强制结束应用。"),
        ["MessageBlockOff"] = ("Shutdown, restart and sign-out are allowed.", "已允许关机、重启和注销。"),
        ["MessageTrayOn"] = ("Closing the window will keep recording in the notification area.",
                             "关闭窗口后会缩到通知区域继续记录。"),
        ["MessageTrayOff"] = ("Closing the window will exit the app.", "关闭窗口后将退出应用。"),
        ["MessageNoRecords"] = ("No records to browse yet.", "还没有可浏览的记录。"),
        ["MessageNoRecordsRecovery"] = ("An unclean shutdown was detected, but there are no records to browse yet.",
                                        "检测到异常中断，但还没有可浏览的记录。"),
        ["MessageCaptureFailed"] = ("Capture failed: {0}", "记录失败：{0}"),

        ["ShutdownBlockReason"] = ("Window Chronicle is protecting the current work session. Turn the switch off in the app first.",
                                   "窗口足迹正在保护当前工作现场。请先在应用中关闭此开关。"),
    };

    private LocalizedStrings()
    {
    }

    public event PropertyChangedEventHandler? PropertyChanged;

    public AppLanguage Preference { get; private set; } = AppLanguage.Auto;

    public bool IsChinese { get; private set; }

    public string this[string key] => Get(key);

    public static string Get(string key)
    {
        if (!Table.TryGetValue(key, out (string En, string Zh) entry))
            return key;
        return Instance.IsChinese ? entry.Zh : entry.En;
    }

    public static string Format(string key, params object[] arguments) =>
        string.Format(CultureInfo.CurrentCulture, Get(key), arguments);

    public void Apply(AppLanguage preference)
    {
        Preference = preference;
        IsChinese = preference switch
        {
            AppLanguage.English => false,
            AppLanguage.Chinese => true,
            _ => SystemPrefersChinese()
        };
        // "Item[]" 是索引器绑定的约定名，一次通知刷新界面上全部词条。
        PropertyChanged?.Invoke(this, new PropertyChangedEventArgs("Item[]"));
    }

    public static string LabelFor(AppLanguage language) => language switch
    {
        AppLanguage.English => Get("LanguageEnglish"),
        AppLanguage.Chinese => Get("LanguageChinese"),
        _ => Get("LanguageAuto")
    };

    private static bool SystemPrefersChinese()
    {
        CultureInfo culture = CultureInfo.CurrentUICulture;
        while (!string.IsNullOrEmpty(culture.Name))
        {
            if (culture.TwoLetterISOLanguageName.Equals("zh", StringComparison.OrdinalIgnoreCase))
                return true;
            CultureInfo parent = culture.Parent;
            if (ReferenceEquals(parent, culture))
                break;
            culture = parent;
        }
        return false;
    }
}
