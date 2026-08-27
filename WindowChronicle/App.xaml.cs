using Microsoft.UI.Xaml;
using System.Text;
using System.Text.Encodings.Web;
using System.Text.Json;
using System.Text.Unicode;
using WindowChronicle.Localization;

namespace WindowChronicle;

public partial class App : Application
{
    private MainWindow? _window;
    private Mutex? _singleInstanceMutex;
    private DispatcherTimer? _smokeTimer;

    public App()
    {
        InitializeComponent();
        UnhandledException += (_, args) =>
        {
            Log.Write("WinUI 未处理异常: " + args.Exception);
            args.Handled = false;
        };
    }

    protected override void OnLaunched(LaunchActivatedEventArgs args)
    {
        string[] commandLine = Environment.GetCommandLineArgs();

        if (TryRunWindowCaptureWorker(commandLine))
            return;
        if (TryRunSelfTest(commandLine))
            return;
        if (TryRunTraySmoke(commandLine))
            return;
        if (TryRunUiSmoke(commandLine))
            return;

        try
        {
            if (SelfInstaller.RelaunchFromInstalledLocationIfNeeded())
            {
                Environment.Exit(0);
                return;
            }
        }
        catch (Exception ex)
        {
            Log.Write("自安装失败: " + ex);
            Environment.Exit(2);
            return;
        }

        _singleInstanceMutex = new Mutex(true, @"Local\WindowChronicle.SingleInstance", out bool createdNew);
        if (!createdNew)
        {
            ShellActions.ShowExistingWindow();
            Environment.Exit(0);
            return;
        }

        bool firstRun = commandLine.Any(value => string.Equals(value, "--first-run", StringComparison.OrdinalIgnoreCase));
        bool startup = commandLine.Any(value => string.Equals(value, "--startup", StringComparison.OrdinalIgnoreCase));
        if (firstRun)
        {
            try { StartupRegistration.SetEnabled(true); }
            catch (Exception ex) { Log.Write("首次启用自启动失败: " + ex.Message); }
        }

        SessionStartInfo session = CrashState.StartSession();
        _window = new MainWindow(session, startup && !session.PreviousRunWasUnclean);
        _window.Activate();
    }

    private static bool TryRunWindowCaptureWorker(string[] args)
    {
        int index = Array.FindIndex(args, value => string.Equals(value, "--capture-window", StringComparison.OrdinalIgnoreCase));
        if (index < 0)
            return false;

        int exitCode = ImageCapture.ExitException;
        try
        {
            if (index + 2 >= args.Length)
                throw new ArgumentException("--capture-window 参数不完整。");
            nint hWnd = new(long.Parse(args[index + 1]));
            exitCode = ImageCapture.CaptureWindow(hWnd, args[index + 2]);
        }
        catch (Exception ex)
        {
            Log.Write("窗口截图工作模式失败: " + ex);
        }
        Environment.Exit(exitCode);
        return true;
    }

    private static bool TryRunSelfTest(string[] args)
    {
        int index = Array.FindIndex(args, value => string.Equals(value, "--self-test", StringComparison.OrdinalIgnoreCase));
        if (index < 0)
            return false;

        string root = index + 1 < args.Length
            ? Path.GetFullPath(args[index + 1])
            : Path.Combine(Path.GetTempPath(), "WindowChronicle-SelfTest");
        Directory.CreateDirectory(root);
        string resultFile = Path.Combine(root, "self-test-result.json");
        try
        {
            CaptureService service = new(root, false);
            CaptureResult result = service.CaptureOnce();
            JsonSerializerOptions options = new()
            {
                WriteIndented = true,
                Encoder = JavaScriptEncoder.Create(UnicodeRanges.All)
            };
            File.WriteAllText(resultFile, JsonSerializer.Serialize(result, options), new UTF8Encoding(true));
            Environment.Exit(0);
        }
        catch (Exception ex)
        {
            File.WriteAllText(resultFile, JsonSerializer.Serialize(new { error = ex.ToString() }), new UTF8Encoding(true));
            Environment.Exit(1);
        }
        return true;
    }

    /// <summary>冒烟测试可以固定界面语言，方便逐一核对两套文案。</summary>
    private static AppLanguage? LanguageOverride(string[] args)
    {
        if (args.Any(value => string.Equals(value, "--force-en", StringComparison.OrdinalIgnoreCase)))
            return AppLanguage.English;
        if (args.Any(value => string.Equals(value, "--force-zh", StringComparison.OrdinalIgnoreCase)))
            return AppLanguage.Chinese;
        return null;
    }

    /// <summary>验证关闭到托盘：窗口收起、进程存活、还能从通知区域还原。</summary>
    private bool TryRunTraySmoke(string[] args)
    {
        int index = Array.FindIndex(args, value => string.Equals(value, "--tray-smoke", StringComparison.OrdinalIgnoreCase));
        if (index < 0)
            return false;

        string root = index + 1 < args.Length
            ? Path.GetFullPath(args[index + 1])
            : Path.Combine(Path.GetTempPath(), "WindowChronicle-TraySmoke");
        Directory.CreateDirectory(root);

        MainWindow window = new(new SessionStartInfo(), false, root, false, null,
            LanguageOverride(args), forceTray: true);
        _window = window;
        window.Activate();
        _smokeTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(4) };
        _smokeTimer.Tick += (_, _) =>
        {
            _smokeTimer.Stop();
            File.WriteAllText(Path.Combine(root, "tray-smoke-ok.txt"), window.RunTrayProbe());
            window.Close();
            Environment.Exit(0);
        };
        _smokeTimer.Start();
        return true;
    }

    private bool TryRunUiSmoke(string[] args)
    {
        int index = Array.FindIndex(args, value => string.Equals(value, "--ui-smoke", StringComparison.OrdinalIgnoreCase));
        bool preview = false;
        bool shutdownSmoke = false;
        if (index < 0)
        {
            index = Array.FindIndex(args, value => string.Equals(value, "--preview-smoke", StringComparison.OrdinalIgnoreCase));
            preview = index >= 0;
        }
        if (index < 0)
        {
            index = Array.FindIndex(args, value => string.Equals(value, "--shutdown-smoke", StringComparison.OrdinalIgnoreCase));
            shutdownSmoke = index >= 0;
        }
        if (index < 0)
            return false;

        string root = index + 1 < args.Length
            ? Path.GetFullPath(args[index + 1])
            : Path.Combine(Path.GetTempPath(), "WindowChronicle-UiSmoke");
        Directory.CreateDirectory(root);
        HistoryEntry? latest = preview ? HistoryManager.ListSnapshots(root, 1).FirstOrDefault() : null;
        _window = new MainWindow(new SessionStartInfo
        {
            PreviousRunWasUnclean = preview,
            LastSnapshotPath = latest?.DirectoryPath
        }, false, root, false, shutdownSmoke ? true : null, LanguageOverride(args));
        _window.Activate();
        _smokeTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(12) };
        _smokeTimer.Tick += (_, _) =>
        {
            _smokeTimer.Stop();
            File.WriteAllText(Path.Combine(root, "ui-smoke-ok.txt"), DateTimeOffset.Now.ToString("O"));
            _window.Close();
            Environment.Exit(0);
        };
        _smokeTimer.Start();
        return true;
    }
}
