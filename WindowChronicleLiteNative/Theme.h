#pragma once

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif

#include <windows.h>
#include <gdiplus.h>

#include <string>
#include <vector>

namespace Chronicle::Ui
{
    // ---------------------------------------------------------------------
    // Fluent 颜色 token。数值取自 Windows 11 的 Light/Dark 主题资源，半透明
    // 层已按其所处底色预先合成为不透明值，这样 GDI 与 GDI+ 都能直接使用。
    // ---------------------------------------------------------------------
    struct Palette
    {
        bool dark = true;

        COLORREF windowBackground = 0;
        COLORREF cardBackground = 0;
        COLORREF cardStroke = 0;

        COLORREF controlBackground = 0;
        COLORREF controlBackgroundHover = 0;
        COLORREF controlBackgroundPressed = 0;
        COLORREF controlStroke = 0;

        COLORREF inputBackground = 0;
        COLORREF inputStroke = 0;
        COLORREF inputUnderline = 0;

        COLORREF textPrimary = 0;
        COLORREF textSecondary = 0;
        COLORREF textTertiary = 0;
        COLORREF textDisabled = 0;

        COLORREF accent = 0;
        COLORREF accentHover = 0;
        COLORREF accentPressed = 0;
        COLORREF textOnAccent = 0;

        COLORREF success = 0;
        COLORREF caution = 0;
        COLORREF critical = 0;

        COLORREF divider = 0;
        COLORREF subtleHover = 0;
        COLORREF subtlePressed = 0;
        COLORREF selection = 0;
        COLORREF selectionText = 0;
        COLORREF imageMat = 0;
    };

    // Fluent type ramp（单位为 96 DPI 下的像素）。
    enum class TextStyle
    {
        Caption,     // 12
        Body,        // 14
        BodyStrong,  // 14 SemiBold
        BodyLarge,   // 18
        Subtitle,    // 20 SemiBold
        Title,       // 28 SemiBold
        Numeric      // 24 SemiBold，用于指标数字
    };

    // 自绘图标。全部用 GDI+ 路径绘制，不依赖 Segoe Fluent Icons，
    // 因此在 Windows 7 上也是同样的矢量效果。
    enum class Glyph
    {
        None,
        Camera,
        Pause,
        Play,
        Folder,
        Eye,
        Clock,
        Windows,
        Image,
        Tab,
        Chevron,
        Warning,
        Settings,
        Trash,
        Power,
        Shield,
        Globe,
        Tray
    };

    bool SystemUsesDarkTheme();
    COLORREF SystemAccentColor(bool dark);
    Palette BuildPalette(bool dark);

    // 进程内共享的当前配色。主窗口在收到 ImmersiveColorSet 通知时调用
    // RefreshPaletteFromSystem()，预览窗口直接读同一份，两个窗口不会不同步。
    const Palette& CurrentPalette();
    void RefreshPaletteFromSystem();

    // 0 = 跟随系统，1 = 强制浅色，2 = 强制深色。仅供冒烟测试固定两套配色，
    // 正常运行时始终是 0。
    void SetPaletteOverride(int mode);

    // DPI ------------------------------------------------------------------
    void EnablePerMonitorDpi();
    UINT DpiForWindowCompat(HWND window);

    class Metrics
    {
    public:
        explicit Metrics(UINT dpi = 96) { Reset(dpi); }
        ~Metrics() { Release(); }
        Metrics(const Metrics&) = delete;
        Metrics& operator=(const Metrics&) = delete;
        void Reset(UINT dpi);
        UINT Dpi() const { return dpi_; }
        int Scale(int dip) const { return MulDiv(dip, static_cast<int>(dpi_), 96); }
        // 字体按 DPI 重建；返回的 HFONT 由 Metrics 拥有。
        HFONT Font(TextStyle style) const;
        void Release();

    private:
        UINT dpi_ = 96;
        mutable HFONT fonts_[7]{};
    };

    // GDI+ 绘制原语 -------------------------------------------------------
    Gdiplus::Color ToGdiColor(COLORREF color, BYTE alpha = 255);
    COLORREF Blend(COLORREF over, COLORREF under, double alpha);

    void FillRoundedRect(Gdiplus::Graphics& graphics, const Gdiplus::RectF& bounds, float radius, COLORREF fill);
    void StrokeRoundedRect(Gdiplus::Graphics& graphics, const Gdiplus::RectF& bounds, float radius, COLORREF stroke,
        float width = 1.0f);
    void FillRoundedRectWithStroke(Gdiplus::Graphics& graphics, const Gdiplus::RectF& bounds, float radius,
        COLORREF fill, COLORREF stroke);
    // Fluent 输入控件底部那条更深的强调线。
    void DrawInputUnderline(Gdiplus::Graphics& graphics, const Gdiplus::RectF& bounds, float radius, COLORREF color,
        float thickness);
    void FillCircle(Gdiplus::Graphics& graphics, float centerX, float centerY, float radius, COLORREF fill);
    void DrawGlyph(Gdiplus::Graphics& graphics, Glyph glyph, const Gdiplus::RectF& box, COLORREF color,
        float strokeWidth);

    // 文本 ----------------------------------------------------------------
    enum TextFlags
    {
        TextLeft = 0x0001,
        TextCenter = 0x0002,
        TextRight = 0x0004,
        TextTop = 0x0010,
        TextMiddle = 0x0020,
        TextBottom = 0x0040,
        TextEllipsis = 0x0100,
        TextWrap = 0x0200,
        TextNoClip = 0x0400
    };

    // 命名为 DrawLabel/MeasureLabel 而非 DrawText/MeasureText，避免与
    // windows.h 中同名的 A/W 宏发生替换。
    void DrawLabel(HDC dc, const std::wstring& text, HFONT font, const RECT& bounds, COLORREF color, unsigned flags);
    SIZE MeasureLabel(HDC dc, const std::wstring& text, HFONT font);

    // 窗口外观 -------------------------------------------------------------
    // 这两项在旧系统上会静默失败，属预期行为。刻意不启用 Mica：客户区由 GDI
    // 绘制，GDI 不保留 alpha，半透明材质会被不透明位块盖掉。
    void ApplyImmersiveDarkMode(HWND window, bool dark);
    void ApplyRoundedCorners(HWND window);
    bool IsImmersiveColorSetChange(UINT message, LPARAM lParam);

    // 应用图标由 GDI+ 现画：强调色圆角方块 + 相机轮廓，和界面里的标记同源。
    // 调用方拥有返回的 HICON，用完需 DestroyIcon。
    HICON CreateAppIcon(int size, COLORREF background, COLORREF foreground);

    // 双缓冲 ---------------------------------------------------------------
    class BufferedPaint
    {
    public:
        BufferedPaint(HWND window, HDC target, const RECT& bounds, COLORREF background);
        ~BufferedPaint();
        HDC Dc() const { return memoryDc_; }

    private:
        HDC target_ = nullptr;
        HDC memoryDc_ = nullptr;
        HBITMAP bitmap_ = nullptr;
        HGDIOBJ previousBitmap_ = nullptr;
        RECT bounds_{};
    };

    // 鼠标离开跟踪，用于 hover 状态。
    void TrackMouseLeave(HWND window);

    std::wstring TruncateMiddle(const std::wstring& value, size_t maximum);
    std::wstring CollapseWhitespace(std::wstring value);
}
