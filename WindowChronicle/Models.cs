using System.Text.Json.Serialization;

namespace WindowChronicle;

internal sealed class SnapshotManifest
{
    public string FormatVersion { get; set; } = "1";
    public string CapturedAtLocal { get; set; } = "";
    public string CapturedAtUtc { get; set; } = "";
    public string SnapshotDirectory { get; set; } = "";
    public RectRecord VirtualDesktop { get; set; } = new();
    public string? FullDesktopScreenshot { get; set; }
    public List<WindowRecord> Windows { get; set; } = new();
    public List<string> Warnings { get; set; } = new();
}

internal sealed class RectRecord
{
    public int X { get; set; }
    public int Y { get; set; }
    public int Width { get; set; }
    public int Height { get; set; }

    public static RectRecord FromRectangle(System.Drawing.Rectangle rectangle) => new()
    {
        X = rectangle.X,
        Y = rectangle.Y,
        Width = rectangle.Width,
        Height = rectangle.Height
    };
}

internal sealed class WindowRecord
{
    public int Index { get; set; }
    public string Handle { get; set; } = "";
    public string Title { get; set; } = "";
    public int ProcessId { get; set; }
    public string ProcessName { get; set; } = "";
    public string ProcessCommandLine { get; set; } = "";
    public string WindowClass { get; set; } = "";
    public bool IsMinimized { get; set; }
    public RectRecord Bounds { get; set; } = new();
    public string? ScreenshotFile { get; set; }
    public string ScreenshotStatus { get; set; } = "";
    public List<ExplorerTabRecord> ExplorerTabs { get; set; } = new();
}

internal sealed class ExplorerTabRecord
{
    public int Index { get; set; }
    public string DisplayName { get; set; } = "";
    public string Location { get; set; } = "";
    public string LocationKind { get; set; } = "";
    public bool IsSelected { get; set; }
}

internal sealed class CaptureResult
{
    public string DirectoryPath { get; set; } = "";
    public int WindowCount { get; set; }
    public int ScreenshotCount { get; set; }
    public int ExplorerTabCount { get; set; }
    public List<string> Warnings { get; set; } = new();
}

internal sealed class SessionStartInfo
{
    public bool PreviousRunWasUnclean { get; init; }
    public string? LastSnapshotPath { get; init; }
}
