#include "Theme.h"

#include <algorithm>
#include <cmath>

#pragma comment(lib, "gdiplus.lib")

using namespace Gdiplus;

namespace Chronicle::Ui
{
    namespace
    {
        constexpr wchar_t PersonalizeKey[] =
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
        constexpr wchar_t AccentKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent";
        constexpr wchar_t DwmKey[] = L"Software\\Microsoft\\Windows\\DWM";

        bool ReadRegistryDword(const wchar_t* subKey, const wchar_t* name, DWORD& value)
        {
            HKEY key = nullptr;
            if (RegOpenKeyExW(HKEY_CURRENT_USER, subKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
                return false;
            DWORD type = 0;
            DWORD size = sizeof(DWORD);
            const LSTATUS status = RegQueryValueExW(key, name, nullptr, &type,
                reinterpret_cast<LPBYTE>(&value), &size);
            RegCloseKey(key);
            return status == ERROR_SUCCESS && type == REG_DWORD;
        }

        bool ReadRegistryBinary(const wchar_t* subKey, const wchar_t* name, std::vector<BYTE>& value)
        {
            HKEY key = nullptr;
            if (RegOpenKeyExW(HKEY_CURRENT_USER, subKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
                return false;
            DWORD type = 0;
            DWORD size = 0;
            LSTATUS status = RegQueryValueExW(key, name, nullptr, &type, nullptr, &size);
            if (status != ERROR_SUCCESS || type != REG_BINARY || size == 0)
            {
                RegCloseKey(key);
                return false;
            }
            value.resize(size);
            status = RegQueryValueExW(key, name, nullptr, &type, value.data(), &size);
            RegCloseKey(key);
            return status == ERROR_SUCCESS;
        }

        double Luminance(COLORREF color)
        {
            return 0.2126 * GetRValue(color) + 0.7152 * GetGValue(color) + 0.0722 * GetBValue(color);
        }

        COLORREF Lighten(COLORREF color, double amount)
        {
            return Blend(RGB(255, 255, 255), color, amount);
        }

        COLORREF Darken(COLORREF color, double amount)
        {
            return Blend(RGB(0, 0, 0), color, amount);
        }

        // 供 GDI+ 绘制圆角矩形使用；半径会被限制在矩形的一半以内，避免退化。
        void BuildRoundedPath(GraphicsPath& path, const RectF& bounds, float radius)
        {
            const float limit = (std::min)(bounds.Width, bounds.Height) / 2.0f;
            const float r = (std::max)(0.0f, (std::min)(radius, limit));
            path.Reset();
            if (r <= 0.01f)
            {
                path.AddRectangle(bounds);
                return;
            }
            const float diameter = r * 2.0f;
            path.AddArc(bounds.X, bounds.Y, diameter, diameter, 180.0f, 90.0f);
            path.AddArc(bounds.GetRight() - diameter, bounds.Y, diameter, diameter, 270.0f, 90.0f);
            path.AddArc(bounds.GetRight() - diameter, bounds.GetBottom() - diameter, diameter, diameter, 0.0f, 90.0f);
            path.AddArc(bounds.X, bounds.GetBottom() - diameter, diameter, diameter, 90.0f, 90.0f);
            path.CloseFigure();
        }

        struct FontFamilyProbe
        {
            const wchar_t* wanted;
            bool found;
        };

        int CALLBACK FontFamilyProc(const LOGFONTW* logFont, const TEXTMETRICW*, DWORD, LPARAM parameter)
        {
            auto* probe = reinterpret_cast<FontFamilyProbe*>(parameter);
            if (_wcsicmp(logFont->lfFaceName, probe->wanted) == 0)
            {
                probe->found = true;
                return 0;
            }
            return 1;
        }

        bool FontFamilyExists(const wchar_t* name)
        {
            HDC screen = GetDC(nullptr);
            if (screen == nullptr)
                return false;
            LOGFONTW query{};
            query.lfCharSet = DEFAULT_CHARSET;
            wcsncpy_s(query.lfFaceName, name, _TRUNCATE);
            FontFamilyProbe probe{ name, false };
            EnumFontFamiliesExW(screen, &query, FontFamilyProc, reinterpret_cast<LPARAM>(&probe), 0);
            ReleaseDC(nullptr, screen);
            return probe.found;
        }

        // Windows 11 拆分了 Segoe UI Variable 的光学尺寸；旧系统统一回退 Segoe UI。
        const wchar_t* UiFontFace(bool large)
        {
            static int cached = -1;
            if (cached < 0)
                cached = FontFamilyExists(L"Segoe UI Variable Text") ? 1 : 0;
            if (cached == 0)
                return L"Segoe UI";
            return large ? L"Segoe UI Variable Display" : L"Segoe UI Variable Text";
        }

        struct StyleSpec
        {
            int pixels;
            LONG weight;
            bool large;
        };

        StyleSpec SpecFor(TextStyle style)
        {
            switch (style)
            {
            case TextStyle::Caption:    return { 12, FW_NORMAL, false };
            case TextStyle::Body:       return { 14, FW_NORMAL, false };
            case TextStyle::BodyStrong: return { 14, FW_SEMIBOLD, false };
            case TextStyle::BodyLarge:  return { 18, FW_NORMAL, false };
            case TextStyle::Subtitle:   return { 20, FW_SEMIBOLD, true };
            case TextStyle::Title:      return { 28, FW_SEMIBOLD, true };
            case TextStyle::Numeric:    return { 24, FW_SEMIBOLD, true };
            }
            return { 14, FW_NORMAL, false };
        }

        int StyleIndex(TextStyle style) { return static_cast<int>(style); }

        using SetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);

        SetWindowAttributeFn DwmSetAttribute()
        {
            static SetWindowAttributeFn function = nullptr;
            static bool resolved = false;
            if (!resolved)
            {
                resolved = true;
                if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll"))
                    function = reinterpret_cast<SetWindowAttributeFn>(
                        GetProcAddress(dwm, "DwmSetWindowAttribute"));
            }
            return function;
        }
    }

    bool SystemUsesDarkTheme()
    {
        DWORD appsUseLightTheme = 1;
        if (!ReadRegistryDword(PersonalizeKey, L"AppsUseLightTheme", appsUseLightTheme))
            return false;
        return appsUseLightTheme == 0;
    }

    COLORREF SystemAccentColor(bool dark)
    {
        // AccentPalette 是 8 组 RGBA，顺序为 Light3 / Light2 / Light1 / Base /
        // Dark1 / Dark2 / Dark3 / Complement。深色主题取偏亮的一档，浅色取偏暗
        // 的一档，与系统控件保持一致。
        std::vector<BYTE> palette;
        if (ReadRegistryBinary(AccentKey, L"AccentPalette", palette) && palette.size() >= 32)
        {
            const size_t index = dark ? 1 : 4;
            const BYTE* entry = palette.data() + index * 4;
            if (entry[3] == 0xFF)
                return RGB(entry[0], entry[1], entry[2]);
        }

        // 回退：DWM 里的基色是 0xAABBGGRR，再自行推导明暗档。
        DWORD raw = 0;
        if (ReadRegistryDword(DwmKey, L"AccentColor", raw))
        {
            const COLORREF base = RGB(raw & 0xFF, (raw >> 8) & 0xFF, (raw >> 16) & 0xFF);
            return dark ? Lighten(base, 0.42) : Darken(base, 0.18);
        }

        return dark ? RGB(0x60, 0xCD, 0xFF) : RGB(0x00, 0x5F, 0xB8);
    }

    Palette BuildPalette(bool dark)
    {
        Palette palette;
        palette.dark = dark;
        palette.accent = SystemAccentColor(dark);

        if (dark)
        {
            palette.windowBackground = RGB(0x20, 0x20, 0x20);
            palette.cardBackground = RGB(0x2B, 0x2B, 0x2B);
            palette.cardStroke = RGB(0x1D, 0x1D, 0x1D);
            palette.controlBackground = RGB(0x2D, 0x2D, 0x2D);
            palette.controlBackgroundHover = RGB(0x32, 0x32, 0x32);
            palette.controlBackgroundPressed = RGB(0x27, 0x27, 0x27);
            palette.controlStroke = RGB(0x3A, 0x3A, 0x3A);
            palette.inputBackground = RGB(0x2D, 0x2D, 0x2D);
            palette.inputStroke = RGB(0x3A, 0x3A, 0x3A);
            palette.inputUnderline = RGB(0x9A, 0x9A, 0x9A);
            palette.textPrimary = RGB(0xFF, 0xFF, 0xFF);
            palette.textSecondary = RGB(0xC8, 0xC8, 0xC8);
            palette.textTertiary = RGB(0x8B, 0x8B, 0x8B);
            palette.textDisabled = RGB(0x5D, 0x5D, 0x5D);
            palette.success = RGB(0x6C, 0xCB, 0x5F);
            palette.caution = RGB(0xFC, 0xE1, 0x00);
            palette.critical = RGB(0xFF, 0x99, 0xA4);
            palette.divider = RGB(0x38, 0x38, 0x38);
            palette.subtleHover = RGB(0x2F, 0x2F, 0x2F);
            palette.subtlePressed = RGB(0x28, 0x28, 0x28);
            palette.imageMat = RGB(0x17, 0x17, 0x17);
        }
        else
        {
            palette.windowBackground = RGB(0xF3, 0xF3, 0xF3);
            palette.cardBackground = RGB(0xFB, 0xFB, 0xFB);
            palette.cardStroke = RGB(0xE5, 0xE5, 0xE5);
            palette.controlBackground = RGB(0xFD, 0xFD, 0xFD);
            palette.controlBackgroundHover = RGB(0xF6, 0xF6, 0xF6);
            palette.controlBackgroundPressed = RGB(0xF0, 0xF0, 0xF0);
            palette.controlStroke = RGB(0xDF, 0xDF, 0xDF);
            palette.inputBackground = RGB(0xFD, 0xFD, 0xFD);
            palette.inputStroke = RGB(0xDF, 0xDF, 0xDF);
            palette.inputUnderline = RGB(0x86, 0x86, 0x86);
            palette.textPrimary = RGB(0x1A, 0x1A, 0x1A);
            palette.textSecondary = RGB(0x64, 0x64, 0x64);
            palette.textTertiary = RGB(0x8D, 0x8D, 0x8D);
            palette.textDisabled = RGB(0xA2, 0xA2, 0xA2);
            palette.success = RGB(0x0F, 0x7B, 0x0F);
            palette.caution = RGB(0x9D, 0x5D, 0x00);
            palette.critical = RGB(0xC4, 0x2B, 0x1C);
            palette.divider = RGB(0xE5, 0xE5, 0xE5);
            palette.subtleHover = RGB(0xED, 0xED, 0xED);
            palette.subtlePressed = RGB(0xE4, 0xE4, 0xE4);
            palette.imageMat = RGB(0xEA, 0xEA, 0xEA);
        }

        // Fluent 的强调按钮悬停/按下用的是同色降低不透明度后与底色合成的结果。
        palette.accentHover = Blend(palette.accent, palette.windowBackground, 0.90);
        palette.accentPressed = Blend(palette.accent, palette.windowBackground, 0.80);
        // 亮强调色配深字、暗强调色配白字，保证对比度。
        palette.textOnAccent = Luminance(palette.accent) > 140.0 ? RGB(0x00, 0x00, 0x00) : RGB(0xFF, 0xFF, 0xFF);
        palette.selection = palette.accent;
        palette.selectionText = palette.textOnAccent;
        return palette;
    }

    namespace
    {
        int g_paletteOverride = 0;

        bool EffectiveDark()
        {
            if (g_paletteOverride == 1) return false;
            if (g_paletteOverride == 2) return true;
            return SystemUsesDarkTheme();
        }
    }

    const Palette& CurrentPalette()
    {
        static Palette palette = BuildPalette(EffectiveDark());
        return palette;
    }

    void RefreshPaletteFromSystem()
    {
        const_cast<Palette&>(CurrentPalette()) = BuildPalette(EffectiveDark());
    }

    void SetPaletteOverride(int mode)
    {
        g_paletteOverride = mode;
        RefreshPaletteFromSystem();
    }

    void EnablePerMonitorDpi()
    {
        // 清单里已声明 PerMonitorV2；这里只是给清单未生效的场景兜底，
        // 三个调用在已声明的进程里会直接失败，属预期。
        using SetContextFn = BOOL(WINAPI*)(HANDLE);
        using SetAwarenessFn = HRESULT(WINAPI*)(int);

        if (HMODULE user32 = GetModuleHandleW(L"user32.dll"))
        {
            if (auto setContext = reinterpret_cast<SetContextFn>(
                GetProcAddress(user32, "SetProcessDpiAwarenessContext")))
            {
                // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
                if (setContext(reinterpret_cast<HANDLE>(-4)))
                    return;
            }
        }
        if (HMODULE shcore = LoadLibraryW(L"shcore.dll"))
        {
            if (auto setAwareness = reinterpret_cast<SetAwarenessFn>(
                GetProcAddress(shcore, "SetProcessDpiAwareness")))
            {
                if (SUCCEEDED(setAwareness(2))) // PROCESS_PER_MONITOR_DPI_AWARE
                    return;
            }
        }
        SetProcessDPIAware();
    }

    UINT DpiForWindowCompat(HWND window)
    {
        using GetDpiFn = UINT(WINAPI*)(HWND);
        if (HMODULE user32 = GetModuleHandleW(L"user32.dll"))
        {
            if (auto getDpi = reinterpret_cast<GetDpiFn>(GetProcAddress(user32, "GetDpiForWindow")))
            {
                const UINT dpi = getDpi(window);
                if (dpi >= 48 && dpi <= 960)
                    return dpi;
            }
        }
        HDC screen = GetDC(window);
        const UINT dpi = screen ? static_cast<UINT>(GetDeviceCaps(screen, LOGPIXELSX)) : 96;
        if (screen)
            ReleaseDC(window, screen);
        return dpi >= 48 ? dpi : 96;
    }

    void Metrics::Reset(UINT dpi)
    {
        Release();
        dpi_ = dpi >= 48 ? dpi : 96;
    }

    HFONT Metrics::Font(TextStyle style) const
    {
        const int index = StyleIndex(style);
        if (fonts_[index] != nullptr)
            return fonts_[index];

        const StyleSpec spec = SpecFor(style);
        LOGFONTW logFont{};
        logFont.lfHeight = -Scale(spec.pixels);
        logFont.lfWeight = spec.weight;
        logFont.lfCharSet = DEFAULT_CHARSET;
        logFont.lfOutPrecision = OUT_TT_PRECIS;
        logFont.lfQuality = CLEARTYPE_QUALITY;
        logFont.lfPitchAndFamily = VARIABLE_PITCH | FF_SWISS;
        wcsncpy_s(logFont.lfFaceName, UiFontFace(spec.large), _TRUNCATE);

        fonts_[index] = CreateFontIndirectW(&logFont);
        return fonts_[index];
    }

    void Metrics::Release()
    {
        for (HFONT& font : fonts_)
        {
            if (font != nullptr)
            {
                DeleteObject(font);
                font = nullptr;
            }
        }
    }

    Gdiplus::Color ToGdiColor(COLORREF color, BYTE alpha)
    {
        return Gdiplus::Color(alpha, GetRValue(color), GetGValue(color), GetBValue(color));
    }

    COLORREF Blend(COLORREF over, COLORREF under, double alpha)
    {
        const double a = (std::max)(0.0, (std::min)(1.0, alpha));
        const auto mix = [a](int top, int bottom)
        {
            return static_cast<int>(std::lround(top * a + bottom * (1.0 - a)));
        };
        return RGB(
            mix(GetRValue(over), GetRValue(under)),
            mix(GetGValue(over), GetGValue(under)),
            mix(GetBValue(over), GetBValue(under)));
    }

    void FillRoundedRect(Graphics& graphics, const RectF& bounds, float radius, COLORREF fill)
    {
        GraphicsPath path;
        BuildRoundedPath(path, bounds, radius);
        SolidBrush brush(ToGdiColor(fill));
        graphics.FillPath(&brush, &path);
    }

    void StrokeRoundedRect(Graphics& graphics, const RectF& bounds, float radius, COLORREF stroke, float width)
    {
        // 沿几何中心线内缩半个笔宽，描边才不会被裁掉一半。
        RectF inset(bounds.X + width / 2.0f, bounds.Y + width / 2.0f,
            (std::max)(0.0f, bounds.Width - width), (std::max)(0.0f, bounds.Height - width));
        GraphicsPath path;
        BuildRoundedPath(path, inset, (std::max)(0.0f, radius - width / 2.0f));
        Pen pen(ToGdiColor(stroke), width);
        graphics.DrawPath(&pen, &path);
    }

    void FillRoundedRectWithStroke(Graphics& graphics, const RectF& bounds, float radius, COLORREF fill,
        COLORREF stroke)
    {
        FillRoundedRect(graphics, bounds, radius, fill);
        StrokeRoundedRect(graphics, bounds, radius, stroke, 1.0f);
    }

    void DrawInputUnderline(Graphics& graphics, const RectF& bounds, float radius, COLORREF color, float thickness)
    {
        // 只保留圆角矩形底边那一段，用裁剪区把上半部分挡掉。
        GraphicsPath path;
        BuildRoundedPath(path, RectF(bounds.X + 0.5f, bounds.Y + 0.5f,
            (std::max)(0.0f, bounds.Width - 1.0f), (std::max)(0.0f, bounds.Height - 1.0f)),
            (std::max)(0.0f, radius - 0.5f));
        graphics.SetClip(RectF(bounds.X, bounds.GetBottom() - thickness - 1.0f, bounds.Width, thickness + 1.0f));
        Pen pen(ToGdiColor(color), thickness);
        graphics.DrawPath(&pen, &path);
        graphics.ResetClip();
    }

    void FillCircle(Graphics& graphics, float centerX, float centerY, float radius, COLORREF fill)
    {
        SolidBrush brush(ToGdiColor(fill));
        graphics.FillEllipse(&brush, centerX - radius, centerY - radius, radius * 2.0f, radius * 2.0f);
    }

    void DrawGlyph(Graphics& graphics, Glyph glyph, const RectF& box, COLORREF color, float strokeWidth)
    {
        if (glyph == Glyph::None || box.Width <= 0.0f || box.Height <= 0.0f)
            return;

        // 图标在 0..1 的归一化空间里定义，再按 box 缩放，任何 DPI 下都清晰。
        const float size = (std::min)(box.Width, box.Height);
        const float left = box.X + (box.Width - size) / 2.0f;
        const float top = box.Y + (box.Height - size) / 2.0f;
        const auto px = [left, size](float value) { return left + value * size; };
        const auto py = [top, size](float value) { return top + value * size; };
        const float stroke = (std::max)(1.0f, strokeWidth);

        Pen pen(ToGdiColor(color), stroke);
        pen.SetStartCap(LineCapRound);
        pen.SetEndCap(LineCapRound);
        pen.SetLineJoin(LineJoinRound);
        SolidBrush brush(ToGdiColor(color));

        switch (glyph)
        {
        case Glyph::Camera:
        {
            RectF body(px(0.08f), py(0.26f), size * 0.84f, size * 0.54f);
            GraphicsPath bodyPath;
            BuildRoundedPath(bodyPath, body, size * 0.12f);
            graphics.DrawPath(&pen, &bodyPath);
            graphics.DrawLine(&pen, px(0.36f), py(0.26f), px(0.42f), py(0.16f));
            graphics.DrawLine(&pen, px(0.42f), py(0.16f), px(0.58f), py(0.16f));
            graphics.DrawLine(&pen, px(0.58f), py(0.16f), px(0.64f), py(0.26f));
            graphics.DrawEllipse(&pen, px(0.36f), py(0.40f), size * 0.28f, size * 0.28f);
            break;
        }
        case Glyph::Pause:
        {
            GraphicsPath bar;
            BuildRoundedPath(bar, RectF(px(0.28f), py(0.20f), size * 0.15f, size * 0.60f), size * 0.05f);
            graphics.FillPath(&brush, &bar);
            BuildRoundedPath(bar, RectF(px(0.57f), py(0.20f), size * 0.15f, size * 0.60f), size * 0.05f);
            graphics.FillPath(&brush, &bar);
            break;
        }
        case Glyph::Play:
        {
            PointF points[3] = {
                PointF(px(0.30f), py(0.18f)),
                PointF(px(0.80f), py(0.50f)),
                PointF(px(0.30f), py(0.82f))
            };
            GraphicsPath triangle;
            triangle.AddPolygon(points, 3);
            graphics.FillPath(&brush, &triangle);
            break;
        }
        case Glyph::Folder:
        {
            GraphicsPath folder;
            folder.AddLine(px(0.08f), py(0.76f), px(0.08f), py(0.26f));
            folder.AddLine(px(0.08f), py(0.26f), px(0.40f), py(0.26f));
            folder.AddLine(px(0.40f), py(0.26f), px(0.48f), py(0.36f));
            folder.AddLine(px(0.48f), py(0.36f), px(0.92f), py(0.36f));
            folder.AddLine(px(0.92f), py(0.36f), px(0.92f), py(0.76f));
            folder.CloseFigure();
            graphics.DrawPath(&pen, &folder);
            break;
        }
        case Glyph::Eye:
        {
            GraphicsPath eye;
            eye.AddBezier(px(0.08f), py(0.50f), px(0.30f), py(0.20f), px(0.70f), py(0.20f), px(0.92f), py(0.50f));
            eye.AddBezier(px(0.92f), py(0.50f), px(0.70f), py(0.80f), px(0.30f), py(0.80f), px(0.08f), py(0.50f));
            graphics.DrawPath(&pen, &eye);
            graphics.DrawEllipse(&pen, px(0.38f), py(0.38f), size * 0.24f, size * 0.24f);
            break;
        }
        case Glyph::Clock:
        {
            graphics.DrawEllipse(&pen, px(0.12f), py(0.12f), size * 0.76f, size * 0.76f);
            graphics.DrawLine(&pen, px(0.50f), py(0.50f), px(0.50f), py(0.28f));
            graphics.DrawLine(&pen, px(0.50f), py(0.50f), px(0.68f), py(0.58f));
            break;
        }
        case Glyph::Windows:
        {
            const float cell = size * 0.34f;
            const float gapped = size * 0.08f;
            GraphicsPath quad;
            BuildRoundedPath(quad, RectF(px(0.12f), py(0.12f), cell, cell), gapped);
            graphics.FillPath(&brush, &quad);
            BuildRoundedPath(quad, RectF(px(0.54f), py(0.12f), cell, cell), gapped);
            graphics.FillPath(&brush, &quad);
            BuildRoundedPath(quad, RectF(px(0.12f), py(0.54f), cell, cell), gapped);
            graphics.FillPath(&brush, &quad);
            BuildRoundedPath(quad, RectF(px(0.54f), py(0.54f), cell, cell), gapped);
            graphics.FillPath(&brush, &quad);
            break;
        }
        case Glyph::Image:
        {
            GraphicsPath frame;
            BuildRoundedPath(frame, RectF(px(0.10f), py(0.18f), size * 0.80f, size * 0.64f), size * 0.10f);
            graphics.DrawPath(&pen, &frame);
            FillCircle(graphics, px(0.34f), py(0.38f), size * 0.07f, color);
            GraphicsPath ridge;
            ridge.AddLine(px(0.16f), py(0.74f), px(0.40f), py(0.50f));
            ridge.AddLine(px(0.40f), py(0.50f), px(0.58f), py(0.66f));
            ridge.AddLine(px(0.58f), py(0.66f), px(0.70f), py(0.55f));
            ridge.AddLine(px(0.70f), py(0.55f), px(0.84f), py(0.70f));
            graphics.DrawPath(&pen, &ridge);
            break;
        }
        case Glyph::Tab:
        {
            GraphicsPath back;
            BuildRoundedPath(back, RectF(px(0.30f), py(0.12f), size * 0.58f, size * 0.58f), size * 0.10f);
            graphics.DrawPath(&pen, &back);
            GraphicsPath front;
            BuildRoundedPath(front, RectF(px(0.12f), py(0.30f), size * 0.58f, size * 0.58f), size * 0.10f);
            SolidBrush cover(ToGdiColor(color, 40));
            graphics.FillPath(&cover, &front);
            graphics.DrawPath(&pen, &front);
            break;
        }
        case Glyph::Chevron:
        {
            graphics.DrawLine(&pen, px(0.28f), py(0.40f), px(0.50f), py(0.62f));
            graphics.DrawLine(&pen, px(0.50f), py(0.62f), px(0.72f), py(0.40f));
            break;
        }
        case Glyph::Warning:
        {
            GraphicsPath triangle;
            triangle.AddLine(px(0.50f), py(0.12f), px(0.94f), py(0.84f));
            triangle.AddLine(px(0.94f), py(0.84f), px(0.06f), py(0.84f));
            triangle.CloseFigure();
            graphics.DrawPath(&pen, &triangle);
            graphics.DrawLine(&pen, px(0.50f), py(0.40f), px(0.50f), py(0.60f));
            FillCircle(graphics, px(0.50f), py(0.72f), stroke * 0.75f, color);
            break;
        }
        case Glyph::Settings:
        {
            graphics.DrawEllipse(&pen, px(0.34f), py(0.34f), size * 0.32f, size * 0.32f);
            for (int index = 0; index < 8; ++index)
            {
                const double angle = index * 3.14159265 / 4.0;
                const float dx = static_cast<float>(std::cos(angle));
                const float dy = static_cast<float>(std::sin(angle));
                graphics.DrawLine(&pen,
                    px(0.50f) + dx * size * 0.28f, py(0.50f) + dy * size * 0.28f,
                    px(0.50f) + dx * size * 0.42f, py(0.50f) + dy * size * 0.42f);
            }
            break;
        }
        case Glyph::Trash:
        {
            graphics.DrawLine(&pen, px(0.14f), py(0.26f), px(0.86f), py(0.26f));
            graphics.DrawLine(&pen, px(0.38f), py(0.26f), px(0.40f), py(0.14f));
            graphics.DrawLine(&pen, px(0.40f), py(0.14f), px(0.60f), py(0.14f));
            graphics.DrawLine(&pen, px(0.60f), py(0.14f), px(0.62f), py(0.26f));
            GraphicsPath can;
            can.AddLine(px(0.22f), py(0.26f), px(0.28f), py(0.86f));
            can.AddLine(px(0.28f), py(0.86f), px(0.72f), py(0.86f));
            can.AddLine(px(0.72f), py(0.86f), px(0.78f), py(0.26f));
            graphics.DrawPath(&pen, &can);
            graphics.DrawLine(&pen, px(0.42f), py(0.40f), px(0.44f), py(0.72f));
            graphics.DrawLine(&pen, px(0.58f), py(0.40f), px(0.56f), py(0.72f));
            break;
        }
        case Glyph::Power:
        {
            graphics.DrawArc(&pen, px(0.16f), py(0.20f), size * 0.68f, size * 0.68f, -60.0f, 300.0f);
            graphics.DrawLine(&pen, px(0.50f), py(0.10f), px(0.50f), py(0.46f));
            break;
        }
        case Glyph::Shield:
        {
            GraphicsPath shield;
            shield.AddLine(px(0.50f), py(0.10f), px(0.86f), py(0.24f));
            shield.AddBezier(px(0.86f), py(0.24f), px(0.86f), py(0.62f), px(0.72f), py(0.80f), px(0.50f), py(0.90f));
            shield.AddBezier(px(0.50f), py(0.90f), px(0.28f), py(0.80f), px(0.14f), py(0.62f), px(0.14f), py(0.24f));
            shield.CloseFigure();
            graphics.DrawPath(&pen, &shield);
            break;
        }
        case Glyph::Globe:
        {
            graphics.DrawEllipse(&pen, px(0.12f), py(0.12f), size * 0.76f, size * 0.76f);
            graphics.DrawEllipse(&pen, px(0.34f), py(0.12f), size * 0.32f, size * 0.76f);
            graphics.DrawLine(&pen, px(0.15f), py(0.34f), px(0.85f), py(0.34f));
            graphics.DrawLine(&pen, px(0.15f), py(0.66f), px(0.85f), py(0.66f));
            break;
        }
        case Glyph::Tray:
        {
            GraphicsPath tray;
            BuildRoundedPath(tray, RectF(px(0.10f), py(0.20f), size * 0.80f, size * 0.60f), size * 0.10f);
            graphics.DrawPath(&pen, &tray);
            graphics.DrawLine(&pen, px(0.10f), py(0.58f), px(0.34f), py(0.58f));
            graphics.DrawLine(&pen, px(0.34f), py(0.58f), px(0.40f), py(0.70f));
            graphics.DrawLine(&pen, px(0.40f), py(0.70f), px(0.60f), py(0.70f));
            graphics.DrawLine(&pen, px(0.60f), py(0.70f), px(0.66f), py(0.58f));
            graphics.DrawLine(&pen, px(0.66f), py(0.58f), px(0.90f), py(0.58f));
            break;
        }
        case Glyph::None:
            break;
        }
    }

    void DrawLabel(HDC dc, const std::wstring& text, HFONT font, const RECT& bounds, COLORREF color, unsigned flags)
    {
        if (text.empty())
            return;
        UINT format = DT_NOPREFIX;
        if (flags & TextCenter) format |= DT_CENTER;
        else if (flags & TextRight) format |= DT_RIGHT;
        else format |= DT_LEFT;

        if (flags & TextWrap)
        {
            format |= DT_WORDBREAK | DT_EDITCONTROL;
        }
        else
        {
            format |= DT_SINGLELINE;
            if (flags & TextMiddle) format |= DT_VCENTER;
            else if (flags & TextBottom) format |= DT_BOTTOM;
            else format |= DT_TOP;
        }
        if (flags & TextEllipsis) format |= DT_END_ELLIPSIS;
        if (flags & TextNoClip) format |= DT_NOCLIP;

        HGDIOBJ previousFont = SelectObject(dc, font);
        const int previousMode = SetBkMode(dc, TRANSPARENT);
        const COLORREF previousColor = SetTextColor(dc, color);
        RECT area = bounds;
        DrawTextW(dc, text.c_str(), -1, &area, format);
        SetTextColor(dc, previousColor);
        SetBkMode(dc, previousMode);
        SelectObject(dc, previousFont);
    }

    SIZE MeasureLabel(HDC dc, const std::wstring& text, HFONT font)
    {
        SIZE size{};
        HGDIOBJ previousFont = SelectObject(dc, font);
        GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &size);
        SelectObject(dc, previousFont);
        return size;
    }

    void ApplyImmersiveDarkMode(HWND window, bool dark)
    {
        auto setAttribute = DwmSetAttribute();
        if (setAttribute == nullptr)
            return;
        const BOOL value = dark ? TRUE : FALSE;
        // 20 是正式的 DWMWA_USE_IMMERSIVE_DARK_MODE；19 是 1809~1903 的旧编号。
        if (FAILED(setAttribute(window, 20, &value, sizeof(value))))
            setAttribute(window, 19, &value, sizeof(value));
    }

    void ApplyRoundedCorners(HWND window)
    {
        auto setAttribute = DwmSetAttribute();
        if (setAttribute == nullptr)
            return;
        const DWORD round = 2; // DWMWCP_ROUND
        setAttribute(window, 33, &round, sizeof(round)); // DWMWA_WINDOW_CORNER_PREFERENCE
    }

    HICON CreateAppIcon(int size, COLORREF background, COLORREF foreground)
    {
        if (size < 8)
            size = 8;

        // 用 top-down 32bpp DIB 当画布，正 stride 直接交给 GDI+ 包装。
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = size;
        info.bmiHeader.biHeight = -size;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;

        void* bits = nullptr;
        HDC screen = GetDC(nullptr);
        HBITMAP colorBitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        ReleaseDC(nullptr, screen);
        if (colorBitmap == nullptr || bits == nullptr)
        {
            if (colorBitmap != nullptr)
                DeleteObject(colorBitmap);
            return nullptr;
        }

        ZeroMemory(bits, static_cast<size_t>(size) * size * 4);
        {
            Bitmap canvas(size, size, size * 4, PixelFormat32bppPARGB, static_cast<BYTE*>(bits));
            Graphics graphics(&canvas);
            graphics.SetSmoothingMode(SmoothingModeAntiAlias);
            graphics.SetPixelOffsetMode(PixelOffsetModeHalf);

            const float inset = size * 0.04f;
            const RectF plate(inset, inset, size - inset * 2.0f, size - inset * 2.0f);
            FillRoundedRect(graphics, plate, size * 0.24f, background);

            RectF glyph = plate;
            glyph.Inflate(-size * 0.22f, -size * 0.22f);
            DrawGlyph(graphics, Glyph::Camera, glyph, foreground, (std::max)(1.0f, size / 16.0f));
        }

        // 32bpp 图标的掩码位图内容会被忽略，但 ICONINFO 仍要求提供一张。
        HBITMAP maskBitmap = CreateBitmap(size, size, 1, 1, nullptr);
        ICONINFO iconInfo{};
        iconInfo.fIcon = TRUE;
        iconInfo.hbmMask = maskBitmap;
        iconInfo.hbmColor = colorBitmap;
        HICON icon = CreateIconIndirect(&iconInfo);

        DeleteObject(colorBitmap);
        if (maskBitmap != nullptr)
            DeleteObject(maskBitmap);
        return icon;
    }

    bool IsImmersiveColorSetChange(UINT message, LPARAM lParam)
    {
        if (message != WM_SETTINGCHANGE || lParam == 0)
            return false;
        const auto* area = reinterpret_cast<const wchar_t*>(lParam);
        return _wcsicmp(area, L"ImmersiveColorSet") == 0;
    }

    BufferedPaint::BufferedPaint(HWND window, HDC target, const RECT& bounds, COLORREF background)
        : target_(target), bounds_(bounds)
    {
        (void)window;
        const int width = (std::max)(1L, bounds.right - bounds.left);
        const int height = (std::max)(1L, bounds.bottom - bounds.top);
        memoryDc_ = CreateCompatibleDC(target);
        bitmap_ = CreateCompatibleBitmap(target, width, height);
        if (memoryDc_ != nullptr && bitmap_ != nullptr)
        {
            previousBitmap_ = SelectObject(memoryDc_, bitmap_);
            RECT full{ 0, 0, width, height };
            HBRUSH brush = CreateSolidBrush(background);
            FillRect(memoryDc_, &full, brush);
            DeleteObject(brush);
            SetViewportOrgEx(memoryDc_, -bounds.left, -bounds.top, nullptr);
        }
    }

    BufferedPaint::~BufferedPaint()
    {
        if (memoryDc_ != nullptr)
        {
            SetViewportOrgEx(memoryDc_, 0, 0, nullptr);
            const int width = (std::max)(1L, bounds_.right - bounds_.left);
            const int height = (std::max)(1L, bounds_.bottom - bounds_.top);
            BitBlt(target_, bounds_.left, bounds_.top, width, height, memoryDc_, 0, 0, SRCCOPY);
            if (previousBitmap_ != nullptr)
                SelectObject(memoryDc_, previousBitmap_);
            DeleteDC(memoryDc_);
        }
        if (bitmap_ != nullptr)
            DeleteObject(bitmap_);
    }

    void TrackMouseLeave(HWND window)
    {
        TRACKMOUSEEVENT tracking{ sizeof(tracking) };
        tracking.dwFlags = TME_LEAVE;
        tracking.hwndTrack = window;
        TrackMouseEvent(&tracking);
    }

    std::wstring TruncateMiddle(const std::wstring& value, size_t maximum)
    {
        if (maximum < 8 || value.size() <= maximum)
            return value;
        const size_t head = (maximum - 1) / 2;
        const size_t tail = maximum - 1 - head;
        return value.substr(0, head) + L"…" + value.substr(value.size() - tail);
    }

    std::wstring CollapseWhitespace(std::wstring value)
    {
        for (wchar_t& ch : value)
        {
            if (ch == L'\r' || ch == L'\n' || ch == L'\t')
                ch = L' ';
        }
        const auto end = std::unique(value.begin(), value.end(), [](wchar_t left, wchar_t right)
        {
            return left == L' ' && right == L' ';
        });
        value.erase(end, value.end());
        const size_t first = value.find_first_not_of(L' ');
        if (first == std::wstring::npos)
            return L"";
        const size_t last = value.find_last_not_of(L' ');
        return value.substr(first, last - first + 1);
    }
}
