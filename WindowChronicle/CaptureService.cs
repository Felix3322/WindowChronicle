using System.Diagnostics;
using System.Drawing;
using System.Text;
using System.Text.Encodings.Web;
using System.Text.Json;
using System.Text.Unicode;

namespace WindowChronicle;

internal sealed class CaptureService
{
    private const long MinimumFreeBytesForImages = 512L * 1024L * 1024L;
    private readonly string _recordsRoot;
    private readonly bool _updateApplicationState;

    internal CaptureService(string recordsRoot, bool updateApplicationState)
    {
        _recordsRoot = recordsRoot;
        _updateApplicationState = updateApplicationState;
    }

    internal CaptureResult CaptureOnce()
    {
        DateTimeOffset now = DateTimeOffset.Now;
        string dayRoot = Path.Combine(_recordsRoot, now.ToString("yyyy-MM-dd"));
        Directory.CreateDirectory(dayRoot);

        string baseName = now.ToString("yyyyMMdd-HHmmss-fff");
        string finalDirectory = UniqueDirectory(Path.Combine(dayRoot, baseName));
        string partialDirectory = finalDirectory + ".partial";
        Directory.CreateDirectory(partialDirectory);

        SnapshotManifest manifest = new()
        {
            CapturedAtLocal = now.ToString("O"),
            CapturedAtUtc = now.UtcDateTime.ToString("O"),
            SnapshotDirectory = finalDirectory,
            VirtualDesktop = RectRecord.FromRectangle(NativeMethods.GetVirtualDesktopRectangle())
        };

        bool captureImages = HasEnoughFreeSpace(partialDirectory, out long availableBytes);
        if (!captureImages)
            manifest.Warnings.Add($"可用空间低于 512 MB，已保留标题和路径记录但跳过截图。可用字节: {availableBytes}");

        int screenshotCount = 0;
        if (captureImages)
        {
            try
            {
                const string desktopFile = "desktop-full.jpg";
                ImageCapture.CaptureVirtualDesktop(Path.Combine(partialDirectory, desktopFile));
                manifest.FullDesktopScreenshot = desktopFile;
                screenshotCount++;
            }
            catch (Exception ex)
            {
                string warning = "全桌面截图失败: " + ex.Message;
                manifest.Warnings.Add(warning);
                Log.Write(warning);
            }
        }

        List<nint> windows = NativeMethods.EnumerateRecordableWindows();
        Dictionary<int, string> commandLines = ProcessCommandLineReader.ReadAll();
        string windowsDirectory = Path.Combine(partialDirectory, "windows");
        if (captureImages)
            Directory.CreateDirectory(windowsDirectory);

        for (int i = 0; i < windows.Count; i++)
        {
            nint hWnd = windows[i];
            WindowRecord record = BuildWindowRecord(hWnd, i + 1, commandLines);
            if (record.WindowClass is "CabinetWClass" or "ExploreWClass")
                record.ExplorerTabs = ExplorerTabReader.Read(hWnd);

            if (captureImages)
            {
                string processPart = SanitizeFilePart(record.ProcessName);
                string relative = Path.Combine("windows", $"window_{record.Index:D3}_{processPart}_{record.ProcessId}.jpg");
                string fullPath = Path.Combine(partialDirectory, relative);
                int exitCode = CaptureWindowInWorker(hWnd, fullPath);
                record.ScreenshotStatus = StatusFromExitCode(exitCode);
                if (File.Exists(fullPath))
                {
                    record.ScreenshotFile = relative.Replace('\\', '/');
                    screenshotCount++;
                }
            }
            else
            {
                record.ScreenshotStatus = "skipped-low-disk-space";
            }
            manifest.Windows.Add(record);
        }

        WriteTextSummary(Path.Combine(partialDirectory, "windows.txt"), manifest);
        WriteManifest(Path.Combine(partialDirectory, "snapshot.json"), manifest);
        Directory.Move(partialDirectory, finalDirectory);

        if (_updateApplicationState)
        {
            CrashState.SaveLastSnapshot(finalDirectory);
            HistoryManager.Cleanup(_recordsRoot, SettingsStore.Load().RetentionDays);
        }

        return new CaptureResult
        {
            DirectoryPath = finalDirectory,
            WindowCount = manifest.Windows.Count,
            ScreenshotCount = screenshotCount,
            ExplorerTabCount = manifest.Windows.Sum(window => window.ExplorerTabs.Count),
            Warnings = manifest.Warnings
        };
    }

    private static WindowRecord BuildWindowRecord(nint hWnd, int index, IReadOnlyDictionary<int, string> commandLines)
    {
        NativeMethods.GetWindowThreadProcessId(hWnd, out uint rawPid);
        int processId = unchecked((int)rawPid);
        string processName = "unknown";
        try
        {
            using Process process = Process.GetProcessById(processId);
            processName = process.ProcessName;
        }
        catch
        {
        }

        NativeMethods.GetWindowRect(hWnd, out NativeMethods.RECT rect);
        return new WindowRecord
        {
            Index = index,
            Handle = $"0x{hWnd:X}",
            Title = NativeMethods.ReadWindowTitle(hWnd),
            ProcessId = processId,
            ProcessName = processName,
            ProcessCommandLine = commandLines.TryGetValue(processId, out string? commandLine) ? commandLine : "",
            WindowClass = NativeMethods.ReadWindowClass(hWnd),
            IsMinimized = NativeMethods.IsIconic(hWnd),
            Bounds = RectRecord.FromRectangle(rect.ToRectangle())
        };
    }

    private static int CaptureWindowInWorker(nint hWnd, string outputPath)
    {
        string executable = Environment.ProcessPath ?? Path.Combine(AppContext.BaseDirectory, "WindowChronicle.exe");
        if (!File.Exists(executable))
            return ImageCapture.ExitException;

        using Process process = new();
        process.StartInfo = new ProcessStartInfo
        {
            FileName = executable,
            WorkingDirectory = AppContext.BaseDirectory,
            UseShellExecute = false,
            CreateNoWindow = true,
            WindowStyle = ProcessWindowStyle.Hidden
        };
        process.StartInfo.ArgumentList.Add("--capture-window");
        process.StartInfo.ArgumentList.Add(hWnd.ToInt64().ToString());
        process.StartInfo.ArgumentList.Add(outputPath);
        try
        {
            if (!process.Start())
                return ImageCapture.ExitException;
            if (!process.WaitForExit(5000))
            {
                try { process.Kill(true); }
                catch { }
                return 40;
            }
            return process.ExitCode;
        }
        catch (Exception ex)
        {
            Log.Write("启动窗口截图工作进程失败: " + ex.Message);
            return ImageCapture.ExitException;
        }
    }

    private static string StatusFromExitCode(int exitCode) => exitCode switch
    {
        ImageCapture.ExitPrintWindow => "captured-printwindow",
        ImageCapture.ExitScreenFallback => "captured-visible-screen-fallback",
        ImageCapture.ExitInvalidWindow => "failed-invalid-window",
        ImageCapture.ExitCaptureFailed => "failed-window-did-not-render",
        ImageCapture.ExitException => "failed-worker-exception",
        40 => "failed-worker-timeout",
        _ => "failed-worker-exit-" + exitCode
    };

    private static bool HasEnoughFreeSpace(string path, out long availableBytes)
    {
        try
        {
            string root = Path.GetPathRoot(Path.GetFullPath(path))!;
            DriveInfo drive = new(root);
            availableBytes = drive.AvailableFreeSpace;
            return availableBytes >= MinimumFreeBytesForImages;
        }
        catch
        {
            availableBytes = -1;
            return true;
        }
    }

    private static string UniqueDirectory(string candidate)
    {
        if (!Directory.Exists(candidate) && !Directory.Exists(candidate + ".partial"))
            return candidate;
        return candidate + "-" + Guid.NewGuid().ToString("N")[..6];
    }

    private static string SanitizeFilePart(string value)
    {
        if (string.IsNullOrWhiteSpace(value))
            return "unknown";
        HashSet<char> invalid = Path.GetInvalidFileNameChars().ToHashSet();
        string cleaned = new(value.Where(ch => !invalid.Contains(ch) && !char.IsWhiteSpace(ch)).ToArray());
        return string.IsNullOrEmpty(cleaned) ? "unknown" : cleaned[..Math.Min(32, cleaned.Length)];
    }

    private static void WriteManifest(string path, SnapshotManifest manifest)
    {
        JsonSerializerOptions options = new()
        {
            WriteIndented = true,
            Encoder = JavaScriptEncoder.Create(UnicodeRanges.All)
        };
        File.WriteAllText(path, JsonSerializer.Serialize(manifest, options), new UTF8Encoding(true));
    }

    private static void WriteTextSummary(string path, SnapshotManifest manifest)
    {
        StringBuilder text = new();
        text.AppendLine("窗口足迹记录");
        text.AppendLine("时间: " + manifest.CapturedAtLocal);
        text.AppendLine("全桌面截图: " + (manifest.FullDesktopScreenshot ?? "未生成"));
        text.AppendLine("窗口数量: " + manifest.Windows.Count);
        text.AppendLine();

        foreach (WindowRecord window in manifest.Windows)
        {
            string title = window.Title.Replace('\r', ' ').Replace('\n', ' ');
            text.AppendLine($"[{window.Index:D3}] {window.ProcessName} ({window.ProcessId}) {window.Handle}");
            text.AppendLine("标题: " + title);
            text.AppendLine("命令行: " + (string.IsNullOrWhiteSpace(window.ProcessCommandLine) ? "不可用" : window.ProcessCommandLine));
            text.AppendLine($"窗口类: {window.WindowClass}; 最小化: {window.IsMinimized}; 截图: {window.ScreenshotStatus}");
            if (!string.IsNullOrWhiteSpace(window.ScreenshotFile))
                text.AppendLine("截图文件: " + window.ScreenshotFile);
            foreach (ExplorerTabRecord tab in window.ExplorerTabs)
                text.AppendLine($"资源管理器 Tab {tab.Index}: {tab.Location} ({tab.LocationKind}){(tab.IsSelected ? " [当前]" : "")}");
            text.AppendLine();
        }

        if (manifest.Warnings.Count > 0)
        {
            text.AppendLine("警告:");
            foreach (string warning in manifest.Warnings)
                text.AppendLine("- " + warning);
        }
        File.WriteAllText(path, text.ToString(), new UTF8Encoding(true));
    }
}
