using Microsoft.Win32;
using System.Globalization;
using System.Management;
using WindowChronicle.Localization;

namespace WindowChronicle;

internal sealed class ChronicleSettings
{
    internal int CaptureIntervalMinutes { get; set; } = 5;
    internal int RetentionDays { get; set; }
    internal bool BlockEndSession { get; set; }
    internal bool MinimizeToTray { get; set; } = true;
    internal AppLanguage Language { get; set; } = AppLanguage.Auto;
}

internal static class SettingsStore
{
    private const string KeyPath = @"Software\WindowChronicle";
    private const string IntervalName = "CaptureIntervalMinutes";
    private const string RetentionName = "RetentionDays";
    private const string BlockName = "BlockEndSession";
    private const string TrayName = "MinimizeToTray";
    private const string LanguageName = "Language";

    internal static ChronicleSettings Load()
    {
        ChronicleSettings settings = new();
        try
        {
            using RegistryKey? key = Registry.CurrentUser.OpenSubKey(KeyPath, false);
            settings.CaptureIntervalMinutes = ReadInt(key, IntervalName, 5, 1, 1440);
            settings.RetentionDays = ReadInt(key, RetentionName, 0, 0, 3650);
            settings.BlockEndSession = ReadInt(key, BlockName, 0, 0, 1) != 0;
            settings.MinimizeToTray = ReadInt(key, TrayName, 1, 0, 1) != 0;
            settings.Language = (AppLanguage)ReadInt(key, LanguageName, 0, 0, 2);
        }
        catch (Exception ex)
        {
            Log.Write("读取设置失败: " + ex.Message);
        }
        return settings;
    }

    internal static void SaveInterval(int minutes) => WriteInt(IntervalName, Math.Clamp(minutes, 1, 1440));
    internal static void SaveRetention(int days) => WriteInt(RetentionName, Math.Clamp(days, 0, 3650));
    internal static void SaveBlockEndSession(bool enabled) => WriteInt(BlockName, enabled ? 1 : 0);
    internal static void SaveMinimizeToTray(bool enabled) => WriteInt(TrayName, enabled ? 1 : 0);
    internal static void SaveLanguage(AppLanguage language) => WriteInt(LanguageName, (int)language);

    private static int ReadInt(RegistryKey? key, string name, int fallback, int minimum, int maximum)
    {
        object? value = key?.GetValue(name);
        return value is int number ? Math.Clamp(number, minimum, maximum) : fallback;
    }

    private static void WriteInt(string name, int value)
    {
        using RegistryKey key = Registry.CurrentUser.CreateSubKey(KeyPath, true);
        key.SetValue(name, value, RegistryValueKind.DWord);
    }
}

internal static class ProcessCommandLineReader
{
    internal static Dictionary<int, string> ReadAll()
    {
        Dictionary<int, string> result = new();
        try
        {
            using ManagementObjectSearcher searcher = new("SELECT ProcessId, CommandLine FROM Win32_Process");
            using ManagementObjectCollection processes = searcher.Get();
            foreach (ManagementObject process in processes)
            {
                using (process)
                {
                    if (process["ProcessId"] is null)
                        continue;
                    int processId = unchecked((int)Convert.ToUInt32(process["ProcessId"], CultureInfo.InvariantCulture));
                    result[processId] = Convert.ToString(process["CommandLine"], CultureInfo.InvariantCulture) ?? "";
                }
            }
        }
        catch (Exception ex)
        {
            Log.Write("读取进程命令行失败: " + ex.Message);
        }
        return result;
    }
}

internal sealed class HistoryEntry
{
    public required string DirectoryPath { get; init; }
    public required string DisplayName { get; init; }
}

internal static class HistoryManager
{
    internal static List<HistoryEntry> ListSnapshots(string recordsRoot, int maximum = 200)
    {
        List<HistoryEntry> entries = new();
        if (!Directory.Exists(recordsRoot))
            return entries;

        try
        {
            foreach (string day in Directory.EnumerateDirectories(recordsRoot))
            {
                if (!DateTime.TryParseExact(Path.GetFileName(day), "yyyy-MM-dd", CultureInfo.InvariantCulture,
                        DateTimeStyles.None, out _))
                    continue;
                foreach (string snapshot in Directory.EnumerateDirectories(day))
                {
                    if (snapshot.EndsWith(".partial", StringComparison.OrdinalIgnoreCase) ||
                        (!File.Exists(Path.Combine(snapshot, "snapshot.json")) &&
                         !File.Exists(Path.Combine(snapshot, "windows.txt"))))
                        continue;
                    entries.Add(new HistoryEntry
                    {
                        DirectoryPath = snapshot,
                        DisplayName = Path.GetFileName(day) + "  " + Path.GetFileName(snapshot)
                    });
                }
            }
        }
        catch (Exception ex)
        {
            Log.Write("枚举历史记录失败: " + ex.Message);
        }
        return entries.OrderByDescending(entry => entry.DirectoryPath, StringComparer.OrdinalIgnoreCase)
            .Take(maximum).ToList();
    }

    internal static int Cleanup(string recordsRoot, int retentionDays)
    {
        if (retentionDays <= 0 || !Directory.Exists(recordsRoot))
            return 0;

        string root = Path.GetFullPath(recordsRoot).TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar;
        DateTime firstDateToKeep = DateTime.Today.AddDays(-(retentionDays - 1));
        int removed = 0;
        foreach (string directory in Directory.EnumerateDirectories(recordsRoot))
        {
            string full = Path.GetFullPath(directory).TrimEnd(Path.DirectorySeparatorChar);
            string name = Path.GetFileName(full);
            if (!full.StartsWith(root, StringComparison.OrdinalIgnoreCase) ||
                !string.Equals(Path.GetDirectoryName(full)?.TrimEnd(Path.DirectorySeparatorChar),
                    root.TrimEnd(Path.DirectorySeparatorChar), StringComparison.OrdinalIgnoreCase) ||
                !DateTime.TryParseExact(name, "yyyy-MM-dd", CultureInfo.InvariantCulture,
                    DateTimeStyles.None, out DateTime date) || date >= firstDateToKeep)
                continue;
            try
            {
                Directory.Delete(full, true);
                removed++;
                Log.Write("按保留期清理历史目录: " + full);
            }
            catch (Exception ex)
            {
                Log.Write("清理历史目录失败: " + full + " | " + ex.Message);
            }
        }
        return removed;
    }
}
