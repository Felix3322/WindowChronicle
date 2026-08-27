using System.Drawing;
using System.Drawing.Drawing2D;
using System.Runtime.InteropServices;
using WindowChronicle.Localization;

namespace WindowChronicle;

internal enum TrayCommand
{
    None,
    Show,
    CaptureNow,
    TogglePause,
    Exit
}

/// <summary>
/// WinUI 3 没有通知区域 API，这里直接用 Shell_NotifyIcon，回调消息复用
/// 主窗口已经挂上的窗口过程。图标现画，与界面里的应用标记同源。
/// </summary>
internal sealed class TrayIcon : IDisposable
{
    internal const uint CallbackMessage = 0x0400 + 21; // WM_APP + 21
    private const uint IconId = 1;

    private readonly nint _window;
    private nint _iconHandle;
    private bool _added;
    private bool _disposed;

    internal TrayIcon(nint window)
    {
        _window = window;
    }

    internal bool IsAdded => _added;

    internal void Show(Color accent, Color foreground)
    {
        if (_disposed)
            return;
        RebuildIcon(accent, foreground);
        if (_added)
        {
            Update();
            return;
        }

        NOTIFYICONDATA data = CreateData();
        data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        data.uCallbackMessage = CallbackMessage;
        data.hIcon = _iconHandle;
        data.szTip = "Window Chronicle";
        _added = Shell_NotifyIcon(NIM_ADD, ref data);
    }

    internal void Update()
    {
        if (!_added)
            return;
        NOTIFYICONDATA data = CreateData();
        data.uFlags = NIF_ICON | NIF_TIP;
        data.hIcon = _iconHandle;
        data.szTip = "Window Chronicle";
        Shell_NotifyIcon(NIM_MODIFY, ref data);
    }

    internal void Remove()
    {
        if (!_added)
            return;
        NOTIFYICONDATA data = CreateData();
        Shell_NotifyIcon(NIM_DELETE, ref data);
        _added = false;
    }

    /// <summary>弹出通知区域菜单，返回用户选择的动作。</summary>
    internal TrayCommand ShowMenu(bool paused)
    {
        nint menu = CreatePopupMenu();
        if (menu == 0)
            return TrayCommand.None;

        AppendMenu(menu, MF_STRING, (nint)TrayCommand.Show, LocalizedStrings.Get("TrayShow"));
        AppendMenu(menu, MF_STRING, (nint)TrayCommand.CaptureNow, LocalizedStrings.Get("TrayCaptureNow"));
        AppendMenu(menu, MF_STRING, (nint)TrayCommand.TogglePause,
            LocalizedStrings.Get(paused ? "ButtonResume" : "ButtonPause"));
        AppendMenu(menu, MF_SEPARATOR, 0, null);
        AppendMenu(menu, MF_STRING, (nint)TrayCommand.Exit, LocalizedStrings.Get("TrayExit"));

        GetCursorPos(out POINT cursor);
        // 不置前台的话，菜单在别处点击时不会消失。
        NativeMethods.SetForegroundWindow(_window);
        int choice = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
            cursor.X, cursor.Y, 0, _window, 0);
        DestroyMenu(menu);

        return Enum.IsDefined(typeof(TrayCommand), choice) ? (TrayCommand)choice : TrayCommand.None;
    }

    public void Dispose()
    {
        if (_disposed)
            return;
        _disposed = true;
        Remove();
        DestroyIconHandle();
    }

    private NOTIFYICONDATA CreateData() => new()
    {
        cbSize = Marshal.SizeOf<NOTIFYICONDATA>(),
        hWnd = _window,
        uID = IconId
    };

    private void RebuildIcon(Color accent, Color foreground)
    {
        int size = Math.Max(16, NativeMethods.GetSystemMetrics(SmCxSmIcon));
        nint previous = _iconHandle;
        _iconHandle = RenderIcon(size, accent, foreground);
        if (previous != 0)
            DestroyIcon(previous);
    }

    private void DestroyIconHandle()
    {
        if (_iconHandle == 0)
            return;
        DestroyIcon(_iconHandle);
        _iconHandle = 0;
    }

    /// <summary>强调色圆角方块 + 相机轮廓，和标题栏里的标记保持一致。</summary>
    private static nint RenderIcon(int size, Color accent, Color foreground)
    {
        using Bitmap bitmap = new(size, size, System.Drawing.Imaging.PixelFormat.Format32bppArgb);
        using (Graphics graphics = Graphics.FromImage(bitmap))
        {
            graphics.SmoothingMode = SmoothingMode.AntiAlias;
            graphics.Clear(Color.Transparent);

            float inset = size * 0.04f;
            RectangleF plate = new(inset, inset, size - inset * 2, size - inset * 2);
            using (GraphicsPath path = RoundedRect(plate, size * 0.24f))
            using (SolidBrush brush = new(accent))
                graphics.FillPath(brush, path);

            float stroke = Math.Max(1f, size / 16f);
            using Pen pen = new(foreground, stroke)
            {
                StartCap = LineCap.Round,
                EndCap = LineCap.Round,
                LineJoin = LineJoin.Round
            };

            float left = plate.Left + plate.Width * 0.22f;
            float top = plate.Top + plate.Height * 0.22f;
            float span = plate.Width * 0.56f;
            float X(float value) => left + value * span;
            float Y(float value) => top + value * span;

            using (GraphicsPath body = RoundedRect(
                new RectangleF(X(0.08f), Y(0.26f), span * 0.84f, span * 0.54f), span * 0.12f))
                graphics.DrawPath(pen, body);
            graphics.DrawLines(pen, new[]
            {
                new PointF(X(0.36f), Y(0.26f)),
                new PointF(X(0.42f), Y(0.16f)),
                new PointF(X(0.58f), Y(0.16f)),
                new PointF(X(0.64f), Y(0.26f))
            });
            graphics.DrawEllipse(pen, X(0.36f), Y(0.40f), span * 0.28f, span * 0.28f);
        }
        return bitmap.GetHicon();
    }

    private static GraphicsPath RoundedRect(RectangleF bounds, float radius)
    {
        float limit = Math.Min(bounds.Width, bounds.Height) / 2f;
        float r = Math.Max(0.5f, Math.Min(radius, limit));
        float d = r * 2f;
        GraphicsPath path = new();
        path.AddArc(bounds.Left, bounds.Top, d, d, 180, 90);
        path.AddArc(bounds.Right - d, bounds.Top, d, d, 270, 90);
        path.AddArc(bounds.Right - d, bounds.Bottom - d, d, d, 0, 90);
        path.AddArc(bounds.Left, bounds.Bottom - d, d, d, 90, 90);
        path.CloseFigure();
        return path;
    }

    // ------------------------------------------------------------- interop

    private const int SmCxSmIcon = 49;
    private const uint NIM_ADD = 0x00000000;
    private const uint NIM_MODIFY = 0x00000001;
    private const uint NIM_DELETE = 0x00000002;
    private const uint NIF_MESSAGE = 0x00000001;
    private const uint NIF_ICON = 0x00000002;
    private const uint NIF_TIP = 0x00000004;
    private const uint MF_STRING = 0x00000000;
    private const uint MF_SEPARATOR = 0x00000800;
    private const uint TPM_RIGHTBUTTON = 0x0002;
    private const uint TPM_RETURNCMD = 0x0100;
    private const uint TPM_NONOTIFY = 0x0080;

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct NOTIFYICONDATA
    {
        internal int cbSize;
        internal nint hWnd;
        internal uint uID;
        internal uint uFlags;
        internal uint uCallbackMessage;
        internal nint hIcon;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)]
        internal string szTip;
        internal uint dwState;
        internal uint dwStateMask;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 256)]
        internal string szInfo;
        internal uint uVersion;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 64)]
        internal string szInfoTitle;
        internal uint dwInfoFlags;
        internal Guid guidItem;
        internal nint hBalloonIcon;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct POINT
    {
        internal int X;
        internal int Y;
    }

    [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool Shell_NotifyIcon(uint message, ref NOTIFYICONDATA data);

    [DllImport("user32.dll")]
    private static extern nint CreatePopupMenu();

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool AppendMenu(nint menu, uint flags, nint id, string? item);

    [DllImport("user32.dll")]
    private static extern int TrackPopupMenu(nint menu, uint flags, int x, int y, int reserved,
        nint window, nint rectangle);

    [DllImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool DestroyMenu(nint menu);

    [DllImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool GetCursorPos(out POINT point);

    [DllImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool DestroyIcon(nint icon);
}
