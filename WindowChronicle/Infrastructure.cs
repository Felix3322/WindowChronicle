using Microsoft.Win32;
using System.Diagnostics;
using System.Text;

namespace WindowChronicle;

internal static class AppPaths
{
    internal static readonly string Root = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "WindowChronicle");
    internal static readonly string Records = Path.Combine(Root, "Records");
    internal static readonly string State = Path.Combine(Root, "State");
    internal static readonly string Logs = Path.Combine(Root, "Logs");
    internal static readonly string InstalledApp = Path.Combine(Root, "App");
    internal static readonly string InstalledExe = Path.Combine(InstalledApp, "WindowChronicle.exe");
    internal static readonly string SessionMarker = Path.Combine(State, "running.marker");
    internal static readonly string LastSnapshot = Path.Combine(State, "last-snapshot.txt");
}

internal static class Log
{
    private static readonly object Gate = new();

    internal static void Write(string message)
    {
        try
        {
            lock (Gate)
            {
                Directory.CreateDirectory(AppPaths.Logs);
                string path = Path.Combine(AppPaths.Logs, "app-" + DateTime.Now.ToString("yyyy-MM-dd") + ".log");
                File.AppendAllText(path, $"{DateTime.Now:yyyy-MM-dd HH:mm:ss.fff} {message}{Environment.NewLine}",
                    new UTF8Encoding(false));
            }
        }
        catch
        {
        }
    }
}

internal static class CrashState
{
    private static readonly object Gate = new();
    private static bool _sessionStarted;
    private static bool _cleaned;

    internal static SessionStartInfo StartSession()
    {
        lock (Gate)
        {
            Directory.CreateDirectory(AppPaths.State);
            bool previousRunWasUnclean = File.Exists(AppPaths.SessionMarker);
            string? lastSnapshot = null;
            try
            {
                if (File.Exists(AppPaths.LastSnapshot))
                {
                    string candidate = File.ReadAllText(AppPaths.LastSnapshot).Trim();
                    if (Directory.Exists(candidate))
                        lastSnapshot = candidate;
                }
            }
            catch (Exception ex)
            {
                Log.Write("读取最近记录状态失败: " + ex.Message);
            }

            string marker = $"pid={Environment.ProcessId}{Environment.NewLine}" +
                            $"startedLocal={DateTimeOffset.Now:O}{Environment.NewLine}" +
                            $"executable={Environment.ProcessPath}{Environment.NewLine}";
            File.WriteAllText(AppPaths.SessionMarker, marker, new UTF8Encoding(false));
            _sessionStarted = true;
            _cleaned = false;

            return new SessionStartInfo
            {
                PreviousRunWasUnclean = previousRunWasUnclean,
                LastSnapshotPath = lastSnapshot
            };
        }
    }

    internal static void MarkCleanExit()
    {
        lock (Gate)
        {
            if (!_sessionStarted || _cleaned)
                return;
            try
            {
                if (File.Exists(AppPaths.SessionMarker))
                    File.Delete(AppPaths.SessionMarker);
                _cleaned = true;
            }
            catch (Exception ex)
            {
                Log.Write("清理会话标记失败: " + ex.Message);
            }
        }
    }

    internal static void SaveLastSnapshot(string path)
    {
        try
        {
            Directory.CreateDirectory(AppPaths.State);
            File.WriteAllText(AppPaths.LastSnapshot, path, new UTF8Encoding(false));
        }
        catch (Exception ex)
        {
            Log.Write("保存最近记录路径失败: " + ex.Message);
        }
    }
}

internal static class StartupRegistration
{
    private const string RunKeyPath = @"Software\Microsoft\Windows\CurrentVersion\Run";
    private const string ValueName = "WindowChronicle";

    internal static bool IsEnabled()
    {
        try
        {
            using RegistryKey? key = Registry.CurrentUser.OpenSubKey(RunKeyPath, false);
            string? value = key?.GetValue(ValueName) as string;
            return !string.IsNullOrWhiteSpace(value);
        }
        catch (Exception ex)
        {
            Log.Write("读取自启动设置失败: " + ex.Message);
            return false;
        }
    }

    internal static void SetEnabled(bool enabled)
    {
        using RegistryKey key = Registry.CurrentUser.CreateSubKey(RunKeyPath, true);
        if (enabled)
            key.SetValue(ValueName, $"\"{AppPaths.InstalledExe}\" --startup", RegistryValueKind.String);
        else
            key.DeleteValue(ValueName, false);
    }
}

internal static class SelfInstaller
{
    internal static bool RelaunchFromInstalledLocationIfNeeded()
    {
        string sourceExecutable = Environment.ProcessPath
            ?? throw new InvalidOperationException("无法确定当前可执行文件路径。");
        string source = Path.GetDirectoryName(Path.GetFullPath(sourceExecutable))!
            .TrimEnd(Path.DirectorySeparatorChar);
        string target = Path.GetFullPath(AppPaths.InstalledApp).TrimEnd(Path.DirectorySeparatorChar);
        if (string.Equals(source, target, StringComparison.OrdinalIgnoreCase))
            return false;

        try
        {
            Directory.CreateDirectory(target);
            File.Copy(sourceExecutable, AppPaths.InstalledExe, true);
            Process.Start(new ProcessStartInfo
            {
                FileName = AppPaths.InstalledExe,
                Arguments = "--first-run",
                WorkingDirectory = target,
                UseShellExecute = true
            });
            return true;
        }
        catch (Exception ex)
        {
            Log.Write("复制应用到本地安装目录失败: " + ex);
            throw new InvalidOperationException("无法安装到 " + target + "。", ex);
        }
    }

}

internal static class ShellActions
{
    internal static void OpenFolder(string path)
    {
        if (!Directory.Exists(path))
            Directory.CreateDirectory(path);
        Process.Start(new ProcessStartInfo
        {
            FileName = "explorer.exe",
            Arguments = $"\"{path}\"",
            UseShellExecute = true
        });
    }

    internal static void ShowExistingWindow()
    {
        nint window = NativeMethods.FindWindow(null, "窗口足迹");
        if (window == 0)
            return;
        NativeMethods.ShowWindow(window, NativeMethods.SwRestore);
        NativeMethods.SetForegroundWindow(window);
    }
}
