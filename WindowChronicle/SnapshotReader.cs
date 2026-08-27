using System.Globalization;
using System.Text.Json;

namespace WindowChronicle;

/// <summary>
/// 读取一次记录写出的 snapshot.json。界面层只依赖这里返回的结构，
/// 不再直接展示 windows.txt 的原始文本。
/// </summary>
internal static class SnapshotReader
{
    private static readonly JsonSerializerOptions Options = new()
    {
        PropertyNameCaseInsensitive = true,
        AllowTrailingCommas = true,
        ReadCommentHandling = JsonCommentHandling.Skip
    };

    internal static SnapshotManifest? Read(string snapshotDirectory)
    {
        try
        {
            string path = Path.Combine(snapshotDirectory, "snapshot.json");
            if (!File.Exists(path))
                return null;
            SnapshotManifest? manifest = JsonSerializer.Deserialize<SnapshotManifest>(
                File.ReadAllText(path), Options);
            if (manifest is null)
                return null;

            // 早期记录没有写 FullDesktopScreenshot，但文件是固定名字的。
            if (string.IsNullOrEmpty(manifest.FullDesktopScreenshot) &&
                File.Exists(Path.Combine(snapshotDirectory, "desktop-full.jpg")))
                manifest.FullDesktopScreenshot = "desktop-full.jpg";
            return manifest;
        }
        catch (Exception ex)
        {
            Log.Write("读取 snapshot.json 失败: " + snapshotDirectory + " | " + ex.Message);
            return null;
        }
    }

    /// <summary>把 CapturedAtLocal（ISO 8601）转成 yyyy-MM-dd HH:mm:ss。</summary>
    internal static string FormatTimestamp(string? iso)
    {
        if (string.IsNullOrWhiteSpace(iso))
            return "";
        return DateTimeOffset.TryParse(iso, CultureInfo.InvariantCulture,
            DateTimeStyles.None, out DateTimeOffset parsed)
            ? parsed.ToString("yyyy-MM-dd HH:mm:ss", CultureInfo.InvariantCulture)
            : iso;
    }

    /// <summary>取记录时间；没有 manifest 时退回目录名 yyyyMMdd-HHmmss-fff。</summary>
    internal static string FormatTime(string snapshotDirectory, SnapshotManifest? manifest, bool withSeconds)
    {
        string format = withSeconds ? "HH:mm:ss" : "HH:mm";
        if (manifest is not null &&
            DateTimeOffset.TryParse(manifest.CapturedAtLocal, CultureInfo.InvariantCulture,
                DateTimeStyles.None, out DateTimeOffset parsed))
            return parsed.ToString(format, CultureInfo.InvariantCulture);

        string name = Path.GetFileName(snapshotDirectory.TrimEnd(Path.DirectorySeparatorChar));
        if (name.Length >= 15 && name[8] == '-')
        {
            string text = name.Substring(9, 2) + ":" + name.Substring(11, 2);
            if (withSeconds)
                text += ":" + name.Substring(13, 2);
            return text;
        }
        return string.IsNullOrEmpty(name) ? "—" : name;
    }

    /// <summary>记录目录的上一级即当天目录，名字形如 yyyy-MM-dd。</summary>
    internal static string DayOf(string snapshotDirectory)
    {
        string? parent = Path.GetDirectoryName(snapshotDirectory.TrimEnd(Path.DirectorySeparatorChar));
        return parent is null ? "" : Path.GetFileName(parent);
    }

    /// <summary>把 manifest 里的相对路径解析成可以直接加载的绝对路径。</summary>
    internal static string? ResolveImage(string snapshotDirectory, string? relative)
    {
        if (string.IsNullOrWhiteSpace(relative))
            return null;
        string path = Path.Combine(snapshotDirectory, relative.Replace('/', Path.DirectorySeparatorChar));
        return File.Exists(path) ? path : null;
    }
}
