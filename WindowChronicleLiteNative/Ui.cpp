#include "WindowChronicleLite.h"
#include "Theme.h"
#include "Strings.h"
#include "UiShared.h"

#include <commctrl.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <exception>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef max
#undef max
#endif
#ifdef min
#undef min
#endif

using namespace Chronicle;
using namespace Chronicle::Ui;
using namespace Gdiplus;

namespace
{
    constexpr wchar_t MainClassName[] = L"WindowChronicleLiteNativeWindow";
    // 窗口标题刻意不本地化：品牌名，同时也是外部定位窗口的稳定标识。
    constexpr wchar_t MainWindowTitle[] = L"Window Chronicle Lite";

    constexpr UINT CaptureDoneMessage = WM_APP + 1;
    constexpr UINT CaptureFailedMessage = WM_APP + 2;
    constexpr UINT ShowRecoveryMessage = WM_APP + 3;
    constexpr UINT EditKeyMessage = WM_APP + 4;
    constexpr UINT TrayCallbackMessage = WM_APP + 5;

    constexpr UINT_PTR CaptureTimer = 1;
    constexpr UINT_PTR SmokeTimer = 2;
    constexpr UINT_PTR TickTimer = 3;

    constexpr UINT TrayIconId = 1;
    constexpr UINT TrayMenuShow = 3001;
    constexpr UINT TrayMenuCapture = 3002;
    constexpr UINT TrayMenuPause = 3003;
    constexpr UINT TrayMenuExit = 3004;
    constexpr UINT LanguageMenuBase = 3100;

    enum Item
    {
        ItemNone = 0,
        ItemCapture,
        ItemPause,
        ItemInterval,
        ItemRetention,
        ItemStartup,
        ItemTray,
        ItemBlockEndSession,
        ItemOpen,
        ItemPreview,
        ItemLanguage,
        ItemScrollThumb
    };

    const Item FocusOrder[] = {
        ItemCapture, ItemPause, ItemInterval, ItemRetention,
        ItemStartup, ItemTray, ItemBlockEndSession, ItemOpen, ItemPreview, ItemLanguage
    };

    constexpr int SettingRowCount = 5;

    enum class RunState
    {
        Running,
        Capturing,
        Paused,
        Failed
    };

    struct ButtonBox
    {
        RECT bounds{};
        RECT icon{};
        RECT text{};
        std::wstring label;
        Glyph glyph = Glyph::None;
        bool accent = false;
        bool enabled = true;
        bool chevron = false;
        RECT chevronBox{};
    };

    struct MetricBox
    {
        RECT bounds{};
        RECT icon{};
        RECT label{};
        RECT value{};
        RECT hint{};
    };

    struct SettingRow
    {
        RECT bounds{};
        RECT icon{};
        RECT title{};
        RECT subtitle{};
        RECT control{};
        RECT suffix{};
    };

    struct Layout
    {
        RECT headerMark{};
        RECT headerTitle{};
        RECT headerSubtitle{};
        ButtonBox language;

        RECT statusCard{};
        RECT statusDot{};
        RECT statusTitle{};
        RECT statusDetail{};
        ButtonBox capture;
        ButtonBox pause;

        MetricBox metrics[4]{};

        RECT settingsHeading{};
        SettingRow rows[SettingRowCount]{};

        RECT storageHeading{};
        RECT storageCard{};
        RECT storageTitle{};
        RECT pathBox{};
        ButtonBox open;
        ButtonBox preview;

        RECT footer{};

        RECT scrollTrack{};
        RECT scrollThumb{};
        bool scrollVisible = false;

        int contentHeight = 0;
    };

    struct AppState
    {
        HWND window = nullptr;
        HWND interval = nullptr;
        HWND retention = nullptr;
        HWND path = nullptr;

        Metrics metrics;
        HBRUSH inputBrush = nullptr;
        COLORREF inputBrushColor = CLR_INVALID;
        HICON largeIcon = nullptr;
        HICON smallIcon = nullptr;

        Layout layout;
        Item hot = ItemNone;
        Item pressed = ItemNone;
        Item focus = ItemNone;

        int scrollY = 0;
        int viewportHeight = 0;
        bool draggingScroll = false;
        int dragOrigin = 0;
        int dragScrollOrigin = 0;

        Settings settings;
        SessionInfo session;
        std::wstring recordsRoot;
        std::wstring lastSnapshot;
        std::wstring statusTitle;
        std::wstring statusDetail;
        std::wstring metricValues[4];

        RunState state = RunState::Running;
        std::atomic<bool> captureRunning{ false };
        bool paused = false;
        bool startupEnabled = false;
        bool normalMode = true;
        bool shutdownSmoke = false;
        bool previewSmoke = false;
        bool traySmoke = false;
        bool cleanExitWritten = false;
        bool trayIconAdded = false;
        bool trayHintShown = false;
        bool exiting = false;
        ULONGLONG nextCaptureTick = 0;
    };

    AppState g_app;
    ULONG_PTR g_gdiplusToken = 0;
    WNDPROC g_editBaseProc = nullptr;

    // ------------------------------------------------------------------
    // 小工具
    // ------------------------------------------------------------------
    int Sc(int dip) { return g_app.metrics.Scale(dip); }

    RECT MakeRect(int left, int top, int width, int height)
    {
        return RECT{ left, top, left + width, top + height };
    }

    bool Contains(const RECT& bounds, POINT point)
    {
        return point.x >= bounds.left && point.x < bounds.right &&
            point.y >= bounds.top && point.y < bounds.bottom;
    }

    RectF ToRectF(const RECT& bounds)
    {
        return RectF(static_cast<float>(bounds.left), static_cast<float>(bounds.top),
            static_cast<float>(bounds.right - bounds.left), static_cast<float>(bounds.bottom - bounds.top));
    }

    std::wstring GetControlText(HWND control)
    {
        const int length = GetWindowTextLengthW(control);
        if (length <= 0)
            return L"";
        std::wstring value(static_cast<size_t>(length) + 1, L'\0');
        GetWindowTextW(control, value.data(), length + 1);
        value.resize(static_cast<size_t>(length));
        return value;
    }

    int ReadNumber(HWND edit, int minimum, int maximum, int fallback)
    {
        const std::wstring text = GetControlText(edit);
        wchar_t* end = nullptr;
        const long parsed = wcstol(text.c_str(), &end, 10);
        if (text.empty() || end == text.c_str() || *end != L'\0')
            return fallback;
        return static_cast<int>((std::max<long>)(minimum, (std::min<long>)(maximum, parsed)));
    }

    void WriteNumber(HWND edit, int value)
    {
        wchar_t text[32]{};
        _snwprintf_s(text, _TRUNCATE, L"%d", value);
        SetWindowTextW(edit, text);
    }

    std::wstring FormatCountdownText(ULONGLONG targetTick)
    {
        const ULONGLONG now = GetTickCount64();
        if (targetTick <= now)
            return S(Str::CountdownSoon);
        const unsigned long long remaining = (targetTick - now + 999) / 1000;
        return FormatCountdown(remaining / 60, remaining % 60);
    }

    Str LanguageLabel(int language)
    {
        switch (language)
        {
        case 1: return Str::LanguageEnglish;
        case 2: return Str::LanguageChinese;
        default: return Str::LanguageAuto;
        }
    }

    // ------------------------------------------------------------------
    // 状态文案
    // ------------------------------------------------------------------
    COLORREF StateColor(const Palette& palette)
    {
        switch (g_app.state)
        {
        case RunState::Capturing: return palette.accent;
        case RunState::Paused:    return palette.caution;
        case RunState::Failed:    return palette.critical;
        case RunState::Running:   break;
        }
        return palette.success;
    }

    void RefreshStatusText()
    {
        switch (g_app.state)
        {
        case RunState::Capturing:
            g_app.statusTitle = S(Str::StatusCapturing);
            g_app.statusDetail = S(Str::DetailCapturing);
            return;
        case RunState::Paused:
            g_app.statusTitle = S(Str::StatusPaused);
            g_app.statusDetail = S(Str::DetailPaused);
            return;
        case RunState::Failed:
            g_app.statusTitle = S(Str::StatusFailed);
            // 详情由失败回调写入，这里不覆盖。
            return;
        case RunState::Running:
            break;
        }

        g_app.statusTitle = S(Str::StatusRecording);
        std::wstring detail = Format(Str::DetailEveryMinutes, g_app.settings.intervalMinutes);
        if (g_app.nextCaptureTick != 0)
            detail += Format(Str::DetailNextIn, FormatCountdownText(g_app.nextCaptureTick));
        g_app.statusDetail = detail;
    }

    void SetState(RunState state)
    {
        g_app.state = state;
        RefreshStatusText();
    }

    void SetCaptureTimer()
    {
        KillTimer(g_app.window, CaptureTimer);
        g_app.nextCaptureTick = 0;
        if (!g_app.paused && g_app.normalMode)
        {
            const UINT milliseconds = static_cast<UINT>(g_app.settings.intervalMinutes) * 60U * 1000U;
            SetTimer(g_app.window, CaptureTimer, milliseconds, nullptr);
            g_app.nextCaptureTick = GetTickCount64() + milliseconds;
        }
    }

    void UpdateMetrics(const CaptureResult* result)
    {
        if (result != nullptr)
        {
            g_app.lastSnapshot = result->directoryPath;
            g_app.metricValues[0] = FormatSnapshotTime(result->directoryPath, false);
            g_app.metricValues[1] = std::to_wstring(result->windowCount);
            g_app.metricValues[2] = std::to_wstring(result->screenshotCount);
            g_app.metricValues[3] = std::to_wstring(result->explorerTabCount);
            return;
        }

        const auto history = ListHistory(g_app.recordsRoot, 1);
        if (history.empty())
        {
            g_app.metricValues[0] = S(Str::MetricNone);
            g_app.metricValues[1] = L"—";
            g_app.metricValues[2] = L"—";
            g_app.metricValues[3] = L"—";
            return;
        }

        // 没有本次结果时，从最近一条记录的 snapshot.json 回填，指标卡不留空。
        g_app.lastSnapshot = history.front().directoryPath;
        g_app.metricValues[0] = FormatSnapshotTime(history.front().directoryPath, false);
        const SnapshotCounts counts = ReadSnapshotCounts(history.front().directoryPath);
        g_app.metricValues[1] = counts.valid ? std::to_wstring(counts.windows) : L"—";
        g_app.metricValues[2] = counts.valid ? std::to_wstring(counts.screenshots) : L"—";
        g_app.metricValues[3] = counts.valid ? std::to_wstring(counts.explorerTabs) : L"—";
    }

    void RequestCapture()
    {
        if (g_app.paused || g_app.captureRunning.exchange(true))
            return;

        SetState(RunState::Capturing);
        InvalidateRect(g_app.window, nullptr, FALSE);

        const HWND target = g_app.window;
        const std::wstring root = g_app.recordsRoot;
        const bool updateState = g_app.normalMode;
        const int retentionDays = g_app.settings.retentionDays;

        std::thread([target, root, updateState, retentionDays]()
        {
            try
            {
                auto result = std::make_unique<CaptureResult>(CaptureOnce(root, updateState));
                if (retentionDays > 0)
                    CleanupHistory(root, retentionDays);
                PostMessageW(target, CaptureDoneMessage, 0, reinterpret_cast<LPARAM>(result.release()));
            }
            catch (const std::exception& error)
            {
                auto message = std::make_unique<std::wstring>(FromUtf8(error.what()));
                PostMessageW(target, CaptureFailedMessage, 0, reinterpret_cast<LPARAM>(message.release()));
            }
            catch (...)
            {
                auto message = std::make_unique<std::wstring>(S(Str::ValueUnknown));
                PostMessageW(target, CaptureFailedMessage, 0, reinterpret_cast<LPARAM>(message.release()));
            }
        }).detach();
    }

    void ApplyShutdownProtection()
    {
        ShutdownBlockReasonDestroy(g_app.window);
        if (g_app.settings.blockEndSession)
            ShutdownBlockReasonCreate(g_app.window, S(Str::ShutdownBlockReason));
    }

    // ------------------------------------------------------------------
    // 通知区域
    // ------------------------------------------------------------------
    // 冒烟测试也需要真正把图标放进通知区域，才能验证关闭到托盘的行为。
    bool TrayAllowed() { return g_app.normalMode || g_app.traySmoke; }

    void FillTrayData(NOTIFYICONDATAW& data)
    {
        ZeroMemory(&data, sizeof(data));
        data.cbSize = sizeof(data);
        data.hWnd = g_app.window;
        data.uID = TrayIconId;
    }

    void AddTrayIcon()
    {
        if (g_app.trayIconAdded || !TrayAllowed() || g_app.window == nullptr)
            return;
        NOTIFYICONDATAW data{};
        FillTrayData(data);
        data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        data.uCallbackMessage = TrayCallbackMessage;
        data.hIcon = g_app.smallIcon;
        wcsncpy_s(data.szTip, MainWindowTitle, _TRUNCATE);
        g_app.trayIconAdded = Shell_NotifyIconW(NIM_ADD, &data) != FALSE;
    }

    void RemoveTrayIcon()
    {
        if (!g_app.trayIconAdded)
            return;
        NOTIFYICONDATAW data{};
        FillTrayData(data);
        Shell_NotifyIconW(NIM_DELETE, &data);
        g_app.trayIconAdded = false;
    }

    void UpdateTrayIcon()
    {
        if (!g_app.trayIconAdded)
            return;
        NOTIFYICONDATAW data{};
        FillTrayData(data);
        data.uFlags = NIF_ICON | NIF_TIP;
        data.hIcon = g_app.smallIcon;
        wcsncpy_s(data.szTip, MainWindowTitle, _TRUNCATE);
        Shell_NotifyIconW(NIM_MODIFY, &data);
    }

    void ShowTrayHint()
    {
        if (!g_app.trayIconAdded || g_app.trayHintShown)
            return;
        NOTIFYICONDATAW data{};
        FillTrayData(data);
        data.uFlags = NIF_INFO;
        data.dwInfoFlags = NIIF_NONE;
        wcsncpy_s(data.szInfoTitle, S(Str::TrayStillRecording), _TRUNCATE);
        wcsncpy_s(data.szInfo, S(Str::TrayStillRecordingText), _TRUNCATE);
        if (Shell_NotifyIconW(NIM_MODIFY, &data))
            g_app.trayHintShown = true;
    }

    void RestoreFromTray()
    {
        ShowWindow(g_app.window, SW_SHOW);
        ShowWindow(g_app.window, SW_RESTORE);
        SetForegroundWindow(g_app.window);
    }

    void HideToTray()
    {
        AddTrayIcon();
        ShowWindow(g_app.window, SW_HIDE);
        ShowTrayHint();
    }

    void RebuildIcons();
    void TogglePause();

    void ShowTrayMenu()
    {
        HMENU menu = CreatePopupMenu();
        if (menu == nullptr)
            return;
        AppendMenuW(menu, MF_STRING, TrayMenuShow, S(Str::TrayShow));
        AppendMenuW(menu, MF_STRING, TrayMenuCapture, S(Str::TrayCaptureNow));
        AppendMenuW(menu, MF_STRING, TrayMenuPause, S(g_app.paused ? Str::ButtonResume : Str::ButtonPause));
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, TrayMenuExit, S(Str::TrayExit));

        POINT cursor{};
        GetCursorPos(&cursor);
        // 不置前台的话，菜单在别处点击时不会消失。
        SetForegroundWindow(g_app.window);
        const int choice = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
            cursor.x, cursor.y, 0, g_app.window, nullptr);
        DestroyMenu(menu);

        switch (choice)
        {
        case TrayMenuShow:
            RestoreFromTray();
            break;
        case TrayMenuCapture:
            RequestCapture();
            break;
        case TrayMenuPause:
            TogglePause();
            break;
        case TrayMenuExit:
            g_app.exiting = true;
            DestroyWindow(g_app.window);
            break;
        default:
            break;
        }
    }

    // ------------------------------------------------------------------
    // 布局
    // ------------------------------------------------------------------
    void LayoutButton(HDC dc, ButtonBox& button, int left, int top, int height, int minimumWidth)
    {
        const int iconSize = Sc(16);
        const int gap = button.glyph == Glyph::None ? 0 : Sc(8);
        const int chevronSize = button.chevron ? Sc(12) : 0;
        const int chevronGap = button.chevron ? Sc(6) : 0;
        const int padding = Sc(16);
        const SIZE textSize = MeasureLabel(dc, button.label, g_app.metrics.Font(TextStyle::Body));
        const int contentWidth = (button.glyph == Glyph::None ? 0 : iconSize) + gap
            + static_cast<int>(textSize.cx) + chevronGap + chevronSize;
        const int width = (std::max)(minimumWidth, contentWidth + padding * 2);

        button.bounds = MakeRect(left, top, width, height);
        const int contentLeft = left + (width - contentWidth) / 2;
        const int centerY = top + height / 2;
        button.icon = button.glyph == Glyph::None
            ? RECT{ 0, 0, 0, 0 }
            : MakeRect(contentLeft, centerY - iconSize / 2, iconSize, iconSize);
        const int textLeft = contentLeft + (button.glyph == Glyph::None ? 0 : iconSize + gap);
        button.text = RECT{ textLeft, top, textLeft + static_cast<int>(textSize.cx), top + height };
        button.chevronBox = button.chevron
            ? MakeRect(button.text.right + chevronGap, centerY - chevronSize / 2, chevronSize, chevronSize)
            : RECT{ 0, 0, 0, 0 };
    }

    int ButtonWidth(HDC dc, const ButtonBox& button, int minimumWidth)
    {
        const int iconSize = button.glyph == Glyph::None ? 0 : Sc(16);
        const int gap = button.glyph == Glyph::None ? 0 : Sc(8);
        const int chevron = button.chevron ? Sc(18) : 0;
        const SIZE textSize = MeasureLabel(dc, button.label, g_app.metrics.Font(TextStyle::Body));
        return (std::max)(minimumWidth, iconSize + gap + static_cast<int>(textSize.cx) + chevron + Sc(32));
    }

    void LayoutSettingRow(HDC dc, SettingRow& row, int left, int top, int width, int height,
        const std::wstring& suffix, int controlWidth)
    {
        row.bounds = MakeRect(left, top, width, height);
        const int padding = Sc(16);
        const int iconSize = Sc(20);
        row.icon = MakeRect(left + padding, top + (height - iconSize) / 2, iconSize, iconSize);

        const int textLeft = row.icon.right + Sc(16);
        const int controlRight = left + width - padding;
        int suffixWidth = 0;
        if (!suffix.empty())
            suffixWidth = static_cast<int>(MeasureLabel(dc, suffix,
                g_app.metrics.Font(TextStyle::Body)).cx) + Sc(8);

        row.suffix = RECT{ controlRight - suffixWidth + Sc(8), top, controlRight, top + height };
        const int controlLeft = controlRight - suffixWidth - controlWidth;
        row.control = MakeRect(controlLeft, top + (height - Sc(32)) / 2, controlWidth, Sc(32));

        const int textRight = controlLeft - Sc(16);
        const int titleHeight = Sc(20);
        const int subtitleHeight = Sc(18);
        const int block = titleHeight + subtitleHeight;
        const int textTop = top + (height - block) / 2;
        row.title = RECT{ textLeft, textTop, textRight, textTop + titleHeight };
        row.subtitle = RECT{ textLeft, textTop + titleHeight, textRight, textTop + block };
    }

    void PositionEdit(HWND edit, const RECT& box)
    {
        if (edit == nullptr)
            return;
        // 输入框外框由父窗口绘制，EDIT 内缩后圆角才不会被方形背景切掉。
        const int insetX = Sc(10);
        const int insetY = Sc(6);
        const int width = box.right - box.left - insetX * 2;
        const int height = box.bottom - box.top - insetY * 2;
        if (width <= 0 || height <= 0 || box.bottom < 0 || box.top > g_app.viewportHeight)
        {
            MoveWindow(edit, -32000, -32000, 10, 10, FALSE);
            return;
        }
        MoveWindow(edit, box.left + insetX, box.top + insetY, width, height, TRUE);
    }

    void RebuildLayout()
    {
        RECT client{};
        GetClientRect(g_app.window, &client);
        const int clientWidth = client.right - client.left;
        g_app.viewportHeight = client.bottom - client.top;

        HDC dc = GetDC(g_app.window);
        Layout& layout = g_app.layout;

        const int pad = Sc(28);
        const int gutter = Sc(12);
        const int contentWidth = (std::max)(Sc(320), clientWidth - pad * 2 - Sc(10));
        const int left = pad;
        int y = -g_app.scrollY + Sc(24);

        // 页眉 -----------------------------------------------------------
        const int markSize = Sc(36);
        layout.headerMark = MakeRect(left, y, markSize, markSize);

        layout.language.label = S(LanguageLabel(g_app.settings.language));
        layout.language.glyph = Glyph::Globe;
        layout.language.chevron = true;
        layout.language.accent = false;
        layout.language.enabled = true;
        const int languageWidth = ButtonWidth(dc, layout.language, Sc(112));
        LayoutButton(dc, layout.language, left + contentWidth - languageWidth, y + Sc(2), Sc(32), languageWidth);

        layout.headerTitle = RECT{ left + markSize + Sc(14), y - Sc(1),
            layout.language.bounds.left - Sc(16), y + Sc(21) };
        layout.headerSubtitle = RECT{ left + markSize + Sc(14), y + Sc(20),
            layout.language.bounds.left - Sc(16), y + markSize + Sc(2) };
        y += markSize + Sc(18);

        // 状态卡 ---------------------------------------------------------
        const int statusHeight = Sc(88);
        layout.statusCard = MakeRect(left, y, contentWidth, statusHeight);
        const int dotSize = Sc(10);
        layout.statusDot = MakeRect(left + Sc(22), y + Sc(28), dotSize, dotSize);

        layout.capture.label = S(Str::ButtonCaptureNow);
        layout.capture.glyph = Glyph::Camera;
        layout.capture.accent = true;
        layout.capture.enabled = g_app.state != RunState::Capturing && !g_app.paused;
        layout.pause.label = S(g_app.paused ? Str::ButtonResume : Str::ButtonPause);
        layout.pause.glyph = g_app.paused ? Glyph::Play : Glyph::Pause;
        layout.pause.accent = false;
        layout.pause.enabled = true;

        const int buttonHeight = Sc(36);
        const int pauseWidth = ButtonWidth(dc, layout.pause, Sc(96));
        const int captureWidth = ButtonWidth(dc, layout.capture, Sc(128));
        const int buttonTop = y + (statusHeight - buttonHeight) / 2;
        const int buttonsRight = left + contentWidth - Sc(20);
        LayoutButton(dc, layout.pause, buttonsRight - pauseWidth, buttonTop, buttonHeight, pauseWidth);
        LayoutButton(dc, layout.capture, buttonsRight - pauseWidth - Sc(8) - captureWidth, buttonTop,
            buttonHeight, captureWidth);

        const int statusTextLeft = layout.statusDot.right + Sc(14);
        const int statusTextRight = layout.capture.bounds.left - Sc(16);
        layout.statusTitle = RECT{ statusTextLeft, y + Sc(20), statusTextRight, y + Sc(46) };
        layout.statusDetail = RECT{ statusTextLeft, y + Sc(46), statusTextRight, y + Sc(68) };
        y += statusHeight + gutter;

        // 指标 -----------------------------------------------------------
        const int metricHeight = Sc(88);
        const int metricGap = Sc(10);
        const int metricWidth = (contentWidth - metricGap * 3) / 4;
        for (int index = 0; index < 4; ++index)
        {
            MetricBox& metric = layout.metrics[index];
            const int metricLeft = left + index * (metricWidth + metricGap);
            const int width = index == 3 ? contentWidth - (metricWidth + metricGap) * 3 : metricWidth;
            metric.bounds = MakeRect(metricLeft, y, width, metricHeight);
            metric.icon = MakeRect(metricLeft + Sc(16), y + Sc(16), Sc(14), Sc(14));
            metric.label = RECT{ metric.icon.right + Sc(8), y + Sc(14), metricLeft + width - Sc(12), y + Sc(32) };
            metric.value = RECT{ metricLeft + Sc(16), y + Sc(34), metricLeft + width - Sc(12), y + Sc(64) };
            metric.hint = RECT{ metricLeft + Sc(16), y + Sc(64), metricLeft + width - Sc(12), y + Sc(82) };
        }
        y += metricHeight + Sc(22);

        // 设置 -----------------------------------------------------------
        layout.settingsHeading = RECT{ left, y, left + contentWidth, y + Sc(24) };
        y += Sc(28);

        const int rowHeight = Sc(62);
        const int rowGap = Sc(4);
        LayoutSettingRow(dc, layout.rows[0], left, y, contentWidth, rowHeight, S(Str::UnitMinutes), Sc(76));
        y += rowHeight + rowGap;
        LayoutSettingRow(dc, layout.rows[1], left, y, contentWidth, rowHeight, S(Str::UnitDays), Sc(76));
        y += rowHeight + rowGap;
        for (int index = 2; index < SettingRowCount; ++index)
        {
            LayoutSettingRow(dc, layout.rows[index], left, y, contentWidth, rowHeight, L"", Sc(44));
            y += rowHeight + (index + 1 == SettingRowCount ? 0 : rowGap);
        }
        y += Sc(22);

        // 存储 -----------------------------------------------------------
        layout.storageHeading = RECT{ left, y, left + contentWidth, y + Sc(24) };
        y += Sc(28);

        const int storageHeight = Sc(104);
        layout.storageCard = MakeRect(left, y, contentWidth, storageHeight);
        layout.storageTitle = RECT{ left + Sc(16), y + Sc(14), left + contentWidth - Sc(16), y + Sc(36) };

        layout.open.label = S(Str::ButtonOpenFolder);
        layout.open.glyph = Glyph::Folder;
        layout.preview.label = S(Str::ButtonBrowse);
        layout.preview.glyph = Glyph::Eye;
        const int storageButtonHeight = Sc(32);
        const int openWidth = ButtonWidth(dc, layout.open, Sc(108));
        const int previewWidth = ButtonWidth(dc, layout.preview, Sc(108));
        const int storageButtonTop = y + Sc(56);
        const int storageRight = left + contentWidth - Sc(16);
        LayoutButton(dc, layout.preview, storageRight - previewWidth, storageButtonTop, storageButtonHeight,
            previewWidth);
        LayoutButton(dc, layout.open, storageRight - previewWidth - Sc(8) - openWidth, storageButtonTop,
            storageButtonHeight, openWidth);
        layout.pathBox = RECT{ left + Sc(16), storageButtonTop,
            layout.open.bounds.left - Sc(12), storageButtonTop + storageButtonHeight };
        y += storageHeight + Sc(20);

        // 页脚 -----------------------------------------------------------
        layout.footer = RECT{ left, y, left + contentWidth, y + Sc(20) };
        y += Sc(20) + Sc(24);

        layout.contentHeight = y + g_app.scrollY;

        // 滚动条 ---------------------------------------------------------
        const int overflow = layout.contentHeight - g_app.viewportHeight;
        layout.scrollVisible = overflow > 0;
        if (layout.scrollVisible)
        {
            const int trackLeft = clientWidth - Sc(12);
            layout.scrollTrack = RECT{ trackLeft, Sc(4), clientWidth - Sc(4), g_app.viewportHeight - Sc(4) };
            const int trackHeight = layout.scrollTrack.bottom - layout.scrollTrack.top;
            const int thumbHeight = (std::max)(Sc(32),
                MulDiv(trackHeight, g_app.viewportHeight, layout.contentHeight));
            const int travel = trackHeight - thumbHeight;
            const int thumbTop = layout.scrollTrack.top +
                (overflow > 0 ? MulDiv(travel, g_app.scrollY, overflow) : 0);
            layout.scrollThumb = RECT{ layout.scrollTrack.left, thumbTop,
                layout.scrollTrack.right, thumbTop + thumbHeight };
        }
        else
        {
            layout.scrollTrack = RECT{ 0, 0, 0, 0 };
            layout.scrollThumb = RECT{ 0, 0, 0, 0 };
        }

        PositionEdit(g_app.interval, layout.rows[0].control);
        PositionEdit(g_app.retention, layout.rows[1].control);
        PositionEdit(g_app.path, layout.pathBox);
        ReleaseDC(g_app.window, dc);
    }

    void ClampScroll()
    {
        const int overflow = g_app.layout.contentHeight - g_app.viewportHeight;
        const int maximum = (std::max)(0, overflow);
        g_app.scrollY = (std::max)(0, (std::min)(maximum, g_app.scrollY));
    }

    void ScrollBy(int delta)
    {
        const int before = g_app.scrollY;
        g_app.scrollY += delta;
        ClampScroll();
        if (g_app.scrollY != before)
        {
            RebuildLayout();
            ClampScroll();
            InvalidateRect(g_app.window, nullptr, FALSE);
        }
    }

    // ------------------------------------------------------------------
    // 命中测试
    // ------------------------------------------------------------------
    Item HitTest(POINT point)
    {
        const Layout& layout = g_app.layout;
        if (layout.scrollVisible && Contains(layout.scrollThumb, point))
            return ItemScrollThumb;
        if (Contains(layout.language.bounds, point))
            return ItemLanguage;
        if (layout.capture.enabled && Contains(layout.capture.bounds, point))
            return ItemCapture;
        if (Contains(layout.pause.bounds, point))
            return ItemPause;
        if (Contains(layout.rows[2].bounds, point))
            return ItemStartup;
        if (Contains(layout.rows[3].bounds, point))
            return ItemTray;
        if (Contains(layout.rows[4].bounds, point))
            return ItemBlockEndSession;
        if (Contains(layout.open.bounds, point))
            return ItemOpen;
        if (Contains(layout.preview.bounds, point))
            return ItemPreview;
        return ItemNone;
    }

    // ------------------------------------------------------------------
    // 绘制
    // ------------------------------------------------------------------
    void DrawCardShape(Graphics& graphics, const RECT& bounds, const Palette& palette)
    {
        FillRoundedRectWithStroke(graphics, ToRectF(bounds), static_cast<float>(Sc(8)),
            palette.cardBackground, palette.cardStroke);
    }

    void DrawFocusRing(Graphics& graphics, const RECT& bounds, const Palette& palette, COLORREF innerColor,
        int radius)
    {
        RECT outer = bounds;
        InflateRect(&outer, Sc(3), Sc(3));
        StrokeRoundedRect(graphics, ToRectF(outer), static_cast<float>(radius + Sc(3)),
            palette.textPrimary, static_cast<float>(Sc(2)));
        RECT inner = bounds;
        InflateRect(&inner, Sc(1), Sc(1));
        StrokeRoundedRect(graphics, ToRectF(inner), static_cast<float>(radius + Sc(1)),
            innerColor, static_cast<float>(Sc(1)));
    }

    void DrawButtonShape(Graphics& graphics, const ButtonBox& button, Item id, const Palette& palette,
        COLORREF surroundColor)
    {
        const bool hot = g_app.hot == id;
        const bool pressed = g_app.pressed == id && hot;
        COLORREF fill;
        COLORREF stroke;
        COLORREF foreground;

        if (!button.enabled)
        {
            fill = button.accent ? Blend(palette.accent, palette.windowBackground, 0.25)
                : palette.controlBackgroundPressed;
            stroke = palette.controlStroke;
            foreground = palette.textDisabled;
        }
        else if (button.accent)
        {
            fill = pressed ? palette.accentPressed : (hot ? palette.accentHover : palette.accent);
            stroke = fill;
            foreground = palette.textOnAccent;
        }
        else
        {
            fill = pressed ? palette.controlBackgroundPressed
                : (hot ? palette.controlBackgroundHover : palette.controlBackground);
            stroke = palette.controlStroke;
            foreground = pressed ? palette.textSecondary : palette.textPrimary;
        }

        const float radius = static_cast<float>(Sc(6));
        const float strokeWidth = static_cast<float>(g_app.metrics.Dpi()) / 96.0f * 1.4f;
        FillRoundedRectWithStroke(graphics, ToRectF(button.bounds), radius, fill, stroke);
        if (button.glyph != Glyph::None)
            DrawGlyph(graphics, button.glyph, ToRectF(button.icon), foreground, strokeWidth);
        if (button.chevron)
            DrawGlyph(graphics, Glyph::Chevron, ToRectF(button.chevronBox), foreground, strokeWidth);
        if (g_app.focus == id)
            DrawFocusRing(graphics, button.bounds, palette, surroundColor, Sc(6));
    }

    void DrawButtonText(HDC dc, const ButtonBox& button, Item id, const Palette& palette)
    {
        const bool hot = g_app.hot == id;
        const bool pressed = g_app.pressed == id && hot;
        COLORREF foreground;
        if (!button.enabled)
            foreground = palette.textDisabled;
        else if (button.accent)
            foreground = palette.textOnAccent;
        else
            foreground = pressed ? palette.textSecondary : palette.textPrimary;
        DrawLabel(dc, button.label, g_app.metrics.Font(TextStyle::Body), button.text, foreground,
            TextLeft | TextMiddle);
    }

    void DrawSwitchShape(Graphics& graphics, const RECT& control, bool on, Item id, const Palette& palette,
        COLORREF surroundColor)
    {
        const bool hot = g_app.hot == id;
        const bool pressed = g_app.pressed == id && hot;

        const int trackWidth = Sc(40);
        const int trackHeight = Sc(20);
        const int trackLeft = control.right - trackWidth;
        const int trackTop = control.top + (control.bottom - control.top - trackHeight) / 2;
        const RECT track = MakeRect(trackLeft, trackTop, trackWidth, trackHeight);
        const float radius = trackHeight / 2.0f;

        COLORREF fill;
        COLORREF stroke;
        COLORREF knob;
        if (on)
        {
            fill = pressed ? palette.accentPressed : (hot ? palette.accentHover : palette.accent);
            stroke = fill;
            knob = palette.textOnAccent;
        }
        else
        {
            fill = pressed ? palette.controlBackgroundPressed
                : (hot ? palette.controlBackgroundHover : palette.controlBackground);
            stroke = palette.dark ? palette.textTertiary : palette.textSecondary;
            knob = palette.textSecondary;
        }
        FillRoundedRect(graphics, ToRectF(track), radius, fill);
        StrokeRoundedRect(graphics, ToRectF(track), radius, stroke, static_cast<float>(Sc(1)));

        // 按下时 Fluent 的滑块会横向拉长一点。
        const float knobRadius = static_cast<float>(on ? Sc(7) : Sc(6)) + (pressed ? Sc(1) * 0.5f : 0.0f);
        const float inset = static_cast<float>(Sc(10));
        const float centerX = on ? track.right - inset : track.left + inset;
        const float centerY = trackTop + trackHeight / 2.0f;
        FillCircle(graphics, centerX, centerY, knobRadius, knob);

        if (g_app.focus == id)
            DrawFocusRing(graphics, track, palette, surroundColor, trackHeight / 2);
    }

    void DrawInputShape(Graphics& graphics, const RECT& box, const Palette& palette, bool focused)
    {
        const float radius = static_cast<float>(Sc(4));
        FillRoundedRectWithStroke(graphics, ToRectF(box), radius, palette.inputBackground, palette.inputStroke);
        DrawInputUnderline(graphics, ToRectF(box), radius,
            focused ? palette.accent : palette.inputUnderline,
            static_cast<float>(focused ? Sc(2) : Sc(1)));
    }

    void PaintShapes(Graphics& graphics, const Palette& palette)
    {
        const Layout& layout = g_app.layout;
        const float strokeWidth = static_cast<float>(g_app.metrics.Dpi()) / 96.0f * 1.4f;

        // 页眉标记
        FillRoundedRect(graphics, ToRectF(layout.headerMark), static_cast<float>(Sc(9)), palette.accent);
        RECT markGlyph = layout.headerMark;
        InflateRect(&markGlyph, -Sc(9), -Sc(9));
        DrawGlyph(graphics, Glyph::Camera, ToRectF(markGlyph), palette.textOnAccent, strokeWidth * 1.07f);
        DrawButtonShape(graphics, layout.language, ItemLanguage, palette, palette.windowBackground);

        // 状态卡
        DrawCardShape(graphics, layout.statusCard, palette);
        const COLORREF stateColor = StateColor(palette);
        const float dotRadius = (layout.statusDot.right - layout.statusDot.left) / 2.0f;
        // 状态点外侧加一圈同色低透明光晕，弱化纯色圆点的生硬感。
        FillCircle(graphics, layout.statusDot.left + dotRadius, layout.statusDot.top + dotRadius,
            dotRadius * 2.0f, Blend(stateColor, palette.cardBackground, 0.20));
        FillCircle(graphics, layout.statusDot.left + dotRadius, layout.statusDot.top + dotRadius,
            dotRadius, stateColor);
        DrawButtonShape(graphics, layout.capture, ItemCapture, palette, palette.cardBackground);
        DrawButtonShape(graphics, layout.pause, ItemPause, palette, palette.cardBackground);

        // 指标卡
        const Glyph metricGlyphs[4] = { Glyph::Clock, Glyph::Windows, Glyph::Image, Glyph::Tab };
        for (int index = 0; index < 4; ++index)
        {
            DrawCardShape(graphics, layout.metrics[index].bounds, palette);
            DrawGlyph(graphics, metricGlyphs[index], ToRectF(layout.metrics[index].icon), palette.accent,
                strokeWidth);
        }

        // 设置行
        const Glyph rowGlyphs[SettingRowCount] = {
            Glyph::Clock, Glyph::Trash, Glyph::Power, Glyph::Tray, Glyph::Shield
        };
        const bool switchStates[SettingRowCount] = {
            false, false, g_app.startupEnabled, g_app.settings.minimizeToTray, g_app.settings.blockEndSession
        };
        const Item switchItems[SettingRowCount] = {
            ItemNone, ItemNone, ItemStartup, ItemTray, ItemBlockEndSession
        };
        for (int index = 0; index < SettingRowCount; ++index)
        {
            const SettingRow& row = layout.rows[index];
            const bool hot = switchItems[index] != ItemNone && g_app.hot == switchItems[index];
            FillRoundedRectWithStroke(graphics, ToRectF(row.bounds), static_cast<float>(Sc(6)),
                hot ? Blend(palette.subtleHover, palette.cardBackground, 0.55) : palette.cardBackground,
                palette.cardStroke);
            DrawGlyph(graphics, rowGlyphs[index], ToRectF(row.icon), palette.textSecondary, strokeWidth);

            if (index < 2)
            {
                const HWND edit = index == 0 ? g_app.interval : g_app.retention;
                DrawInputShape(graphics, row.control, palette, GetFocus() == edit);
            }
            else
            {
                DrawSwitchShape(graphics, row.control, switchStates[index], switchItems[index],
                    palette, palette.cardBackground);
            }
        }

        // 存储卡
        DrawCardShape(graphics, layout.storageCard, palette);
        DrawInputShape(graphics, layout.pathBox, palette, GetFocus() == g_app.path);
        DrawButtonShape(graphics, layout.open, ItemOpen, palette, palette.cardBackground);
        DrawButtonShape(graphics, layout.preview, ItemPreview, palette, palette.cardBackground);

        // 滚动条
        if (layout.scrollVisible)
        {
            const bool active = g_app.hot == ItemScrollThumb || g_app.draggingScroll;
            RECT thumb = layout.scrollThumb;
            if (!active)
                thumb.left = thumb.right - Sc(3);
            const float radius = (thumb.right - thumb.left) / 2.0f;
            if (active)
                FillRoundedRect(graphics, ToRectF(layout.scrollTrack),
                    static_cast<float>(layout.scrollTrack.right - layout.scrollTrack.left) / 2.0f,
                    Blend(palette.cardBackground, palette.windowBackground, 0.85));
            FillRoundedRect(graphics, ToRectF(thumb), radius,
                active ? palette.textSecondary : palette.textTertiary);
        }
    }

    void PaintTexts(HDC dc, const Palette& palette)
    {
        const Layout& layout = g_app.layout;

        DrawLabel(dc, S(Str::AppName), g_app.metrics.Font(TextStyle::Subtitle), layout.headerTitle,
            palette.textPrimary, TextLeft | TextBottom | TextEllipsis);
        DrawLabel(dc, S(Str::AppSubtitle), g_app.metrics.Font(TextStyle::Caption), layout.headerSubtitle,
            palette.textTertiary, TextLeft | TextTop | TextEllipsis);
        DrawButtonText(dc, layout.language, ItemLanguage, palette);

        DrawLabel(dc, g_app.statusTitle, g_app.metrics.Font(TextStyle::BodyLarge), layout.statusTitle,
            palette.textPrimary, TextLeft | TextMiddle | TextEllipsis);
        DrawLabel(dc, g_app.statusDetail, g_app.metrics.Font(TextStyle::Caption), layout.statusDetail,
            palette.textSecondary, TextLeft | TextMiddle | TextEllipsis);
        DrawButtonText(dc, layout.capture, ItemCapture, palette);
        DrawButtonText(dc, layout.pause, ItemPause, palette);

        const Str metricLabels[4] = {
            Str::MetricLastCapture, Str::MetricWindows, Str::MetricScreenshots, Str::MetricTabs
        };
        const Str metricHints[4] = {
            Str::MetricHintLocalTime, Str::MetricHintTopLevel, Str::MetricHintDesktop, Str::MetricHintTabPaths
        };
        for (int index = 0; index < 4; ++index)
        {
            const MetricBox& metric = layout.metrics[index];
            DrawLabel(dc, S(metricLabels[index]), g_app.metrics.Font(TextStyle::Caption), metric.label,
                palette.textSecondary, TextLeft | TextMiddle | TextEllipsis);
            DrawLabel(dc, g_app.metricValues[index], g_app.metrics.Font(TextStyle::Numeric), metric.value,
                palette.textPrimary, TextLeft | TextMiddle | TextEllipsis);
            DrawLabel(dc, S(metricHints[index]), g_app.metrics.Font(TextStyle::Caption), metric.hint,
                palette.textTertiary, TextLeft | TextMiddle | TextEllipsis);
        }

        DrawLabel(dc, S(Str::SectionSettings), g_app.metrics.Font(TextStyle::BodyStrong), layout.settingsHeading,
            palette.textPrimary, TextLeft | TextMiddle);

        const Str rowTitles[SettingRowCount] = {
            Str::RowIntervalTitle, Str::RowRetentionTitle, Str::RowStartupTitle,
            Str::RowTrayTitle, Str::RowBlockTitle
        };
        const Str rowSubtitles[SettingRowCount] = {
            Str::RowIntervalSubtitle, Str::RowRetentionSubtitle, Str::RowStartupSubtitle,
            Str::RowTraySubtitle, Str::RowBlockSubtitle
        };
        for (int index = 0; index < SettingRowCount; ++index)
        {
            const SettingRow& row = layout.rows[index];
            DrawLabel(dc, S(rowTitles[index]), g_app.metrics.Font(TextStyle::Body), row.title,
                palette.textPrimary, TextLeft | TextMiddle | TextEllipsis);
            DrawLabel(dc, S(rowSubtitles[index]), g_app.metrics.Font(TextStyle::Caption), row.subtitle,
                palette.textTertiary, TextLeft | TextMiddle | TextEllipsis);
        }
        DrawLabel(dc, S(Str::UnitMinutes), g_app.metrics.Font(TextStyle::Body), layout.rows[0].suffix,
            palette.textSecondary, TextLeft | TextMiddle);
        DrawLabel(dc, S(Str::UnitDays), g_app.metrics.Font(TextStyle::Body), layout.rows[1].suffix,
            palette.textSecondary, TextLeft | TextMiddle);

        DrawLabel(dc, S(Str::SectionStorage), g_app.metrics.Font(TextStyle::BodyStrong), layout.storageHeading,
            palette.textPrimary, TextLeft | TextMiddle);
        DrawLabel(dc, S(Str::StorageNote), g_app.metrics.Font(TextStyle::Caption), layout.storageTitle,
            palette.textTertiary, TextLeft | TextMiddle | TextEllipsis);
        DrawButtonText(dc, layout.open, ItemOpen, palette);
        DrawButtonText(dc, layout.preview, ItemPreview, palette);

        DrawLabel(dc, S(Str::FooterFiles), g_app.metrics.Font(TextStyle::Caption), layout.footer,
            palette.textTertiary, TextLeft | TextMiddle | TextEllipsis);
    }

    void PaintMain(HWND window)
    {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        RECT client{};
        GetClientRect(window, &client);
        const Palette& palette = CurrentPalette();

        {
            BufferedPaint buffer(window, dc, client, palette.windowBackground);
            {
                Graphics graphics(buffer.Dc());
                graphics.SetSmoothingMode(SmoothingModeAntiAlias);
                graphics.SetPixelOffsetMode(PixelOffsetModeHalf);
                PaintShapes(graphics, palette);
            }
            // Graphics 已析构，HDC 状态归还后再用 GDI 画文字，两套 API 不会互相干扰。
            PaintTexts(buffer.Dc(), palette);
        }

        EndPaint(window, &paint);
    }

    // ------------------------------------------------------------------
    // 交互
    // ------------------------------------------------------------------
    void SaveEditSetting(Item item)
    {
        if (item == ItemInterval)
        {
            const int value = ReadNumber(g_app.interval, 1, 1440, g_app.settings.intervalMinutes);
            const bool changed = value != g_app.settings.intervalMinutes;
            g_app.settings.intervalMinutes = value;
            WriteNumber(g_app.interval, value);
            if (g_app.normalMode)
                SaveInterval(value);
            if (changed)
                SetCaptureTimer();
            RefreshStatusText();
        }
        else if (item == ItemRetention)
        {
            const int value = ReadNumber(g_app.retention, 0, 3650, g_app.settings.retentionDays);
            g_app.settings.retentionDays = value;
            WriteNumber(g_app.retention, value);
            if (g_app.normalMode)
                SaveRetention(value);
        }
        InvalidateRect(g_app.window, nullptr, FALSE);
    }

    void TogglePause()
    {
        g_app.paused = !g_app.paused;
        SetCaptureTimer();
        SetState(g_app.paused ? RunState::Paused : RunState::Running);
        RebuildLayout();
        InvalidateRect(g_app.window, nullptr, FALSE);
        if (!g_app.paused)
            RequestCapture();
    }

    void RebuildIcons()
    {
        const Palette& palette = CurrentPalette();
        HICON previousLarge = g_app.largeIcon;
        HICON previousSmall = g_app.smallIcon;

        g_app.largeIcon = CreateAppIcon(GetSystemMetrics(SM_CXICON), palette.accent, palette.textOnAccent);
        g_app.smallIcon = CreateAppIcon(GetSystemMetrics(SM_CXSMICON), palette.accent, palette.textOnAccent);

        if (g_app.window != nullptr)
        {
            SendMessageW(g_app.window, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(g_app.largeIcon));
            SendMessageW(g_app.window, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(g_app.smallIcon));
        }
        UpdateTrayIcon();

        // 先换上新图标再销毁旧的，避免窗口短暂没有图标。
        if (previousLarge != nullptr) DestroyIcon(previousLarge);
        if (previousSmall != nullptr) DestroyIcon(previousSmall);
    }

    void ApplyLanguage(int language, bool persist)
    {
        g_app.settings.language = language;
        SetLanguage(static_cast<Language>(language));
        if (persist && g_app.normalMode)
            SaveLanguage(language);
        RefreshStatusText();
        UpdateMetrics(nullptr);
        RebuildLayout();
        UpdateTrayIcon();
        RefreshPreviewTheme();
        InvalidateRect(g_app.window, nullptr, TRUE);
    }

    void ShowLanguageMenu()
    {
        HMENU menu = CreatePopupMenu();
        if (menu == nullptr)
            return;
        for (int option = 0; option <= 2; ++option)
        {
            const UINT flags = MF_STRING | (g_app.settings.language == option ? MF_CHECKED : MF_UNCHECKED);
            AppendMenuW(menu, flags, LanguageMenuBase + option, S(LanguageLabel(option)));
        }

        const RECT& anchor = g_app.layout.language.bounds;
        POINT origin{ anchor.left, anchor.bottom + Sc(4) };
        ClientToScreen(g_app.window, &origin);
        SetForegroundWindow(g_app.window);
        const int choice = TrackPopupMenu(menu, TPM_LEFTALIGN | TPM_RETURNCMD | TPM_NONOTIFY,
            origin.x, origin.y, 0, g_app.window, nullptr);
        DestroyMenu(menu);

        if (choice >= static_cast<int>(LanguageMenuBase) && choice <= static_cast<int>(LanguageMenuBase) + 2)
            ApplyLanguage(choice - static_cast<int>(LanguageMenuBase), true);
    }

    void Activate(Item item)
    {
        switch (item)
        {
        case ItemCapture:
            if (g_app.layout.capture.enabled)
                RequestCapture();
            break;
        case ItemPause:
            TogglePause();
            break;
        case ItemStartup:
            g_app.startupEnabled = !g_app.startupEnabled;
            if (g_app.normalMode)
            {
                SetStartupEnabled(g_app.startupEnabled);
                g_app.startupEnabled = IsStartupEnabled();
            }
            InvalidateRect(g_app.window, nullptr, FALSE);
            break;
        case ItemTray:
            g_app.settings.minimizeToTray = !g_app.settings.minimizeToTray;
            if (g_app.normalMode)
                SaveMinimizeToTray(g_app.settings.minimizeToTray);
            if (!g_app.settings.minimizeToTray && IsWindowVisible(g_app.window))
                RemoveTrayIcon();
            InvalidateRect(g_app.window, nullptr, FALSE);
            break;
        case ItemBlockEndSession:
            g_app.settings.blockEndSession = !g_app.settings.blockEndSession;
            if (g_app.normalMode)
                SaveBlockEndSession(g_app.settings.blockEndSession);
            ApplyShutdownProtection();
            InvalidateRect(g_app.window, nullptr, FALSE);
            break;
        case ItemOpen:
            OpenFolder(g_app.recordsRoot);
            break;
        case ItemPreview:
            ShowPreviewWindow(g_app.window, g_app.recordsRoot, false, g_app.lastSnapshot);
            break;
        case ItemLanguage:
            ShowLanguageMenu();
            break;
        default:
            break;
        }
    }

    void MoveFocus(int delta)
    {
        const int count = static_cast<int>(_countof(FocusOrder));
        int current = -1;
        const HWND focused = GetFocus();
        if (focused == g_app.interval)
            current = 2;
        else if (focused == g_app.retention)
            current = 3;
        else
        {
            for (int index = 0; index < count; ++index)
            {
                if (FocusOrder[index] == g_app.focus)
                {
                    current = index;
                    break;
                }
            }
        }

        int next = current < 0 ? (delta > 0 ? 0 : count - 1) : (current + delta + count) % count;
        const Item target = FocusOrder[next];
        if (target == ItemInterval || target == ItemRetention)
        {
            g_app.focus = ItemNone;
            HWND edit = target == ItemInterval ? g_app.interval : g_app.retention;
            SetFocus(edit);
            SendMessageW(edit, EM_SETSEL, 0, -1);
        }
        else
        {
            g_app.focus = target;
            SetFocus(g_app.window);
        }
        InvalidateRect(g_app.window, nullptr, FALSE);
    }

    LRESULT CALLBACK EditProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (message == WM_KEYDOWN && (wParam == VK_TAB || wParam == VK_RETURN))
        {
            SendMessageW(GetParent(window), EditKeyMessage, wParam, reinterpret_cast<LPARAM>(window));
            return 0;
        }
        if (message == WM_CHAR && (wParam == VK_TAB || wParam == VK_RETURN))
            return 0; // 吞掉，避免单行 EDIT 发出提示音
        if (message == WM_SETFOCUS || message == WM_KILLFOCUS)
        {
            // 焦点下划线由父窗口绘制，需要同步重画。
            LRESULT result = CallWindowProcW(g_editBaseProc, window, message, wParam, lParam);
            InvalidateRect(GetParent(window), nullptr, FALSE);
            return result;
        }
        return CallWindowProcW(g_editBaseProc, window, message, wParam, lParam);
    }

    HWND CreateEdit(HWND parent, DWORD extraStyle)
    {
        HWND edit = CreateWindowExW(0, WC_EDITW, L"",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | extraStyle,
            0, 0, 0, 0, parent, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (edit == nullptr)
            return nullptr;
        if (g_editBaseProc == nullptr)
            g_editBaseProc = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(edit, GWLP_WNDPROC));
        SetWindowLongPtrW(edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(EditProc));
        return edit;
    }

    void ApplyFontsToEdits()
    {
        HFONT font = g_app.metrics.Font(TextStyle::Body);
        for (HWND edit : { g_app.interval, g_app.retention, g_app.path })
        {
            if (edit != nullptr)
                SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        }
    }

    void ApplyWindowTheme()
    {
        const Palette& palette = CurrentPalette();
        ApplyImmersiveDarkMode(g_app.window, palette.dark);
        ApplyRoundedCorners(g_app.window);
        if (g_app.inputBrush != nullptr && g_app.inputBrushColor != palette.inputBackground)
        {
            DeleteObject(g_app.inputBrush);
            g_app.inputBrush = nullptr;
        }
        if (g_app.inputBrush == nullptr)
        {
            g_app.inputBrush = CreateSolidBrush(palette.inputBackground);
            g_app.inputBrushColor = palette.inputBackground;
        }
        RebuildIcons();
        RefreshPreviewTheme();
    }

    void CreateMainControls(HWND window)
    {
        g_app.metrics.Reset(DpiForWindowCompat(window));
        g_app.interval = CreateEdit(window, ES_NUMBER);
        g_app.retention = CreateEdit(window, ES_NUMBER);
        g_app.path = CreateEdit(window, ES_READONLY);
        ApplyFontsToEdits();

        WriteNumber(g_app.interval, g_app.settings.intervalMinutes);
        WriteNumber(g_app.retention, g_app.settings.retentionDays);
        SetWindowTextW(g_app.path, g_app.recordsRoot.c_str());
        g_app.startupEnabled = g_app.normalMode && IsStartupEnabled();

        ApplyWindowTheme();
        UpdateMetrics(nullptr);
        SetState(g_app.paused ? RunState::Paused : RunState::Running);
        RebuildLayout();
    }

    void FinishSmokeTest()
    {
        if (g_app.traySmoke)
        {
            // 关闭到托盘：窗口应当收起但进程继续存活，托盘图标已注册。
            g_app.settings.minimizeToTray = true;
            SendMessageW(g_app.window, WM_CLOSE, 0, 0);
            std::ostringstream report;
            report << "tray-added=" << (g_app.trayIconAdded ? 1 : 0)
                << "\r\nwindow-visible=" << (IsWindowVisible(g_app.window) ? 1 : 0)
                << "\r\nwindow-alive=" << (IsWindow(g_app.window) ? 1 : 0) << "\r\n";

            // 托盘菜单的“退出”走的是同一条真正退出的路径。
            RestoreFromTray();
            report << "restored-visible=" << (IsWindowVisible(g_app.window) ? 1 : 0) << "\r\n";
            WriteUtf8File(Combine(g_app.recordsRoot, L"tray-smoke-ok.txt"), report.str());
            g_app.exiting = true;
            DestroyWindow(g_app.window);
            return;
        }

        if (g_app.shutdownSmoke)
        {
            const bool original = g_app.settings.blockEndSession;
            g_app.settings.blockEndSession = false;
            const LRESULT allowed = SendMessageW(g_app.window, WM_QUERYENDSESSION, 0, 0);
            g_app.settings.blockEndSession = true;
            const LRESULT blocked = SendMessageW(g_app.window, WM_QUERYENDSESSION, 0, 0);
            g_app.settings.blockEndSession = original;
            std::ostringstream report;
            report << "protection-off=" << allowed << "\r\nprotection-on=" << blocked << "\r\n";
            WriteUtf8File(Combine(g_app.recordsRoot, L"shutdown-smoke-ok.txt"), report.str());
        }
        else
        {
            HWND previewWindow = PreviewWindowHandle();
            if (g_app.previewSmoke && previewWindow != nullptr)
            {
                SelectPreviewSmokeItem();
                UpdateWindow(previewWindow);
                WriteUtf8File(Combine(g_app.recordsRoot, L"preview-smoke-layout.txt"), PreviewSmokeSummary());
            }
            const HWND captured = g_app.previewSmoke && previewWindow != nullptr ? previewWindow : g_app.window;
            CaptureWindowImage(captured, Combine(g_app.recordsRoot,
                g_app.previewSmoke ? L"preview-smoke.jpg" : L"ui-smoke.jpg"));
            WriteUtf8File(Combine(g_app.recordsRoot,
                g_app.previewSmoke ? L"preview-smoke-ok.txt" : L"ui-smoke-ok.txt"), "ok\r\n");
        }
        g_app.exiting = true;
        DestroyWindow(g_app.window);
    }

    LRESULT CALLBACK MainWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        switch (message)
        {
        case WM_CREATE:
            g_app.window = window;
            CreateMainControls(window);
            ApplyShutdownProtection();
            SetCaptureTimer();
            SetTimer(window, TickTimer, 1000, nullptr);
            if (g_app.normalMode)
                RequestCapture();
            if (g_app.previewSmoke)
                PostMessageW(window, ShowRecoveryMessage, FALSE, 0);
            if (!g_app.normalMode)
                SetTimer(window, SmokeTimer, g_app.previewSmoke ? 4500 : 1500, nullptr);
            return 0;

        case WM_SIZE:
            RebuildLayout();
            ClampScroll();
            RebuildLayout();
            InvalidateRect(window, nullptr, FALSE);
            return 0;

        case WM_GETMINMAXINFO:
        {
            auto* limits = reinterpret_cast<MINMAXINFO*>(lParam);
            const int dpi = static_cast<int>(g_app.metrics.Dpi());
            limits->ptMinTrackSize.x = MulDiv(760, dpi, 96);
            limits->ptMinTrackSize.y = MulDiv(480, dpi, 96);
            return 0;
        }

        case WM_DPICHANGED:
        {
            g_app.metrics.Reset(HIWORD(wParam));
            ApplyFontsToEdits();
            const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
            SetWindowPos(window, nullptr, suggested->left, suggested->top,
                suggested->right - suggested->left, suggested->bottom - suggested->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
            RebuildLayout();
            ClampScroll();
            RebuildLayout();
            InvalidateRect(window, nullptr, TRUE);
            return 0;
        }

        case WM_SETTINGCHANGE:
            if (IsImmersiveColorSetChange(message, lParam))
            {
                RefreshPaletteFromSystem();
                ApplyWindowTheme();
                InvalidateRect(window, nullptr, TRUE);
                return 0;
            }
            break;

        case WM_ERASEBKGND:
            return 1; // 全部由 WM_PAINT 的离屏缓冲绘制

        case WM_PAINT:
            PaintMain(window);
            return 0;

        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORSTATIC:
        {
            const Palette& palette = CurrentPalette();
            HDC dc = reinterpret_cast<HDC>(wParam);
            const bool readOnly = reinterpret_cast<HWND>(lParam) == g_app.path;
            SetTextColor(dc, readOnly ? palette.textSecondary : palette.textPrimary);
            SetBkColor(dc, palette.inputBackground);
            return reinterpret_cast<LRESULT>(g_app.inputBrush);
        }

        case WM_MOUSEMOVE:
        {
            POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            if (g_app.draggingScroll)
            {
                const Layout& layout = g_app.layout;
                const int trackHeight = layout.scrollTrack.bottom - layout.scrollTrack.top;
                const int thumbHeight = layout.scrollThumb.bottom - layout.scrollThumb.top;
                const int travel = (std::max)(1, trackHeight - thumbHeight);
                const int overflow = (std::max)(0, layout.contentHeight - g_app.viewportHeight);
                g_app.scrollY = g_app.dragScrollOrigin +
                    MulDiv(point.y - g_app.dragOrigin, overflow, travel);
                ClampScroll();
                RebuildLayout();
                InvalidateRect(window, nullptr, FALSE);
                return 0;
            }
            const Item hit = HitTest(point);
            if (hit != g_app.hot)
            {
                g_app.hot = hit;
                TrackMouseLeave(window);
                InvalidateRect(window, nullptr, FALSE);
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            if (g_app.hot != ItemNone)
            {
                g_app.hot = ItemNone;
                InvalidateRect(window, nullptr, FALSE);
            }
            return 0;

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT && g_app.hot != ItemNone && g_app.hot != ItemScrollThumb)
            {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            break;

        case WM_LBUTTONDOWN:
        {
            POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            const Item hit = HitTest(point);
            if (hit == ItemScrollThumb)
            {
                g_app.draggingScroll = true;
                g_app.dragOrigin = point.y;
                g_app.dragScrollOrigin = g_app.scrollY;
                SetCapture(window);
                return 0;
            }
            if (hit != ItemNone)
            {
                g_app.pressed = hit;
                g_app.focus = hit;
                SetFocus(window);
                SetCapture(window);
                InvalidateRect(window, nullptr, FALSE);
            }
            else
            {
                g_app.focus = ItemNone;
                SetFocus(window);
                InvalidateRect(window, nullptr, FALSE);
            }
            return 0;
        }

        case WM_LBUTTONUP:
        {
            POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            if (g_app.draggingScroll)
            {
                g_app.draggingScroll = false;
                ReleaseCapture();
                InvalidateRect(window, nullptr, FALSE);
                return 0;
            }
            const Item pressed = g_app.pressed;
            g_app.pressed = ItemNone;
            if (pressed != ItemNone)
            {
                ReleaseCapture();
                InvalidateRect(window, nullptr, FALSE);
                if (HitTest(point) == pressed)
                    Activate(pressed);
            }
            return 0;
        }

        case WM_MOUSEWHEEL:
            ScrollBy(-GET_WHEEL_DELTA_WPARAM(wParam) * Sc(64) / WHEEL_DELTA);
            return 0;

        case WM_KEYDOWN:
            if (wParam == VK_TAB)
            {
                MoveFocus(GetKeyState(VK_SHIFT) < 0 ? -1 : 1);
                return 0;
            }
            if (wParam == VK_SPACE || wParam == VK_RETURN)
            {
                if (g_app.focus != ItemNone)
                    Activate(g_app.focus);
                return 0;
            }
            if (wParam == VK_NEXT) { ScrollBy(g_app.viewportHeight - Sc(40)); return 0; }
            if (wParam == VK_PRIOR) { ScrollBy(-(g_app.viewportHeight - Sc(40))); return 0; }
            if (wParam == VK_HOME) { ScrollBy(-g_app.layout.contentHeight); return 0; }
            if (wParam == VK_END) { ScrollBy(g_app.layout.contentHeight); return 0; }
            if (wParam == VK_ESCAPE)
            {
                if (g_app.settings.minimizeToTray && g_app.normalMode)
                    HideToTray();
                else
                    ShowWindow(window, SW_MINIMIZE);
                return 0;
            }
            break;

        case EditKeyMessage:
        {
            HWND edit = reinterpret_cast<HWND>(lParam);
            SaveEditSetting(edit == g_app.interval ? ItemInterval : ItemRetention);
            if (wParam == VK_TAB)
            {
                g_app.focus = edit == g_app.interval ? ItemInterval : ItemRetention;
                MoveFocus(GetKeyState(VK_SHIFT) < 0 ? -1 : 1);
            }
            else
            {
                g_app.focus = ItemNone;
                SetFocus(window);
                InvalidateRect(window, nullptr, FALSE);
            }
            return 0;
        }

        case WM_COMMAND:
            if (HIWORD(wParam) == EN_KILLFOCUS)
            {
                HWND edit = reinterpret_cast<HWND>(lParam);
                if (edit == g_app.interval)
                    SaveEditSetting(ItemInterval);
                else if (edit == g_app.retention)
                    SaveEditSetting(ItemRetention);
            }
            return 0;

        case TrayCallbackMessage:
            if (LOWORD(lParam) == WM_LBUTTONDBLCLK || LOWORD(lParam) == WM_LBUTTONUP)
                RestoreFromTray();
            else if (LOWORD(lParam) == WM_RBUTTONUP || LOWORD(lParam) == WM_CONTEXTMENU)
                ShowTrayMenu();
            return 0;

        case WM_TIMER:
            if (wParam == CaptureTimer)
                RequestCapture();
            else if (wParam == SmokeTimer)
                FinishSmokeTest();
            else if (wParam == TickTimer)
            {
                if (g_app.state == RunState::Running && g_app.nextCaptureTick != 0)
                {
                    RefreshStatusText();
                    InvalidateRect(window, &g_app.layout.statusDetail, FALSE);
                }
            }
            return 0;

        case CaptureDoneMessage:
        {
            std::unique_ptr<CaptureResult> result(reinterpret_cast<CaptureResult*>(lParam));
            g_app.captureRunning = false;
            UpdateMetrics(result.get());
            SetCaptureTimer();
            SetState(g_app.paused ? RunState::Paused : RunState::Running);
            if (!result->warnings.empty())
                g_app.statusDetail += Format(Str::WarningsSuffix, static_cast<int>(result->warnings.size()));
            RebuildLayout();
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        }

        case CaptureFailedMessage:
        {
            std::unique_ptr<std::wstring> error(reinterpret_cast<std::wstring*>(lParam));
            g_app.captureRunning = false;
            SetState(RunState::Failed);
            g_app.statusDetail = S(Str::CaptureFailedPrefix) + CollapseWhitespace(*error);
            RebuildLayout();
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        }

        case ShowRecoveryMessage:
        {
            const std::wstring requested = g_app.session.lastSnapshotPath.empty()
                ? g_app.lastSnapshot : g_app.session.lastSnapshotPath;
            ShowPreviewWindow(window, g_app.recordsRoot, wParam != FALSE, requested);
            return 0;
        }

        case WM_QUERYENDSESSION:
            if (g_app.settings.blockEndSession)
            {
                ApplyShutdownProtection();
                return FALSE;
            }
            return TRUE;

        case WM_ENDSESSION:
            if (wParam && g_app.normalMode && !g_app.settings.blockEndSession)
            {
                MarkCleanExit();
                g_app.cleanExitWritten = true;
            }
            return 0;

        case WM_CLOSE:
            // 开启“关闭到托盘”后，关闭按钮只是收起窗口，记录继续进行。
            if (!g_app.exiting && TrayAllowed() && g_app.settings.minimizeToTray)
            {
                HideToTray();
                return 0;
            }
            DestroyWindow(window);
            return 0;

        case WM_DESTROY:
            KillTimer(window, CaptureTimer);
            KillTimer(window, SmokeTimer);
            KillTimer(window, TickTimer);
            RemoveTrayIcon();
            ShutdownBlockReasonDestroy(window);
            ClosePreviewWindow();
            if (g_app.normalMode && !g_app.cleanExitWritten)
            {
                MarkCleanExit();
                g_app.cleanExitWritten = true;
            }
            if (g_app.inputBrush != nullptr)
            {
                DeleteObject(g_app.inputBrush);
                g_app.inputBrush = nullptr;
            }
            if (g_app.largeIcon != nullptr) { DestroyIcon(g_app.largeIcon); g_app.largeIcon = nullptr; }
            if (g_app.smallIcon != nullptr) { DestroyIcon(g_app.smallIcon); g_app.smallIcon = nullptr; }
            g_app.metrics.Release();
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(window, message, wParam, lParam);
    }

    std::vector<std::wstring> CommandLineArguments()
    {
        int count = 0;
        LPWSTR* values = CommandLineToArgvW(GetCommandLineW(), &count);
        std::vector<std::wstring> arguments;
        if (values != nullptr)
        {
            for (int index = 0; index < count; ++index)
                arguments.emplace_back(values[index]);
            LocalFree(values);
        }
        return arguments;
    }

    bool HasArgument(const std::vector<std::wstring>& arguments, const wchar_t* value)
    {
        return std::any_of(arguments.begin(), arguments.end(), [&](const std::wstring& argument)
        {
            return _wcsicmp(argument.c_str(), value) == 0;
        });
    }

    int ArgumentIndex(const std::vector<std::wstring>& arguments, const wchar_t* value)
    {
        for (size_t index = 0; index < arguments.size(); ++index)
            if (_wcsicmp(arguments[index].c_str(), value) == 0)
                return static_cast<int>(index);
        return -1;
    }

    bool RegisterWindowClasses(HINSTANCE instance)
    {
        WNDCLASSEXW mainClass{ sizeof(mainClass) };
        mainClass.style = CS_HREDRAW | CS_VREDRAW;
        mainClass.lpfnWndProc = MainWindowProc;
        mainClass.hInstance = instance;
        mainClass.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        mainClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        mainClass.hbrBackground = nullptr; // 背景全部由离屏缓冲绘制
        mainClass.lpszClassName = MainClassName;
        mainClass.hIconSm = mainClass.hIcon;
        if (!RegisterClassExW(&mainClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            return false;
        return RegisterPreviewClass(instance);
    }
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand)
{
    EnablePerMonitorDpi();
    INITCOMMONCONTROLSEX controls{ sizeof(controls), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&controls);
    GdiplusStartupInput gdiplusInput;
    GdiplusStartup(&g_gdiplusToken, &gdiplusInput, nullptr);

    const auto arguments = CommandLineArguments();
    const int captureWindowIndex = ArgumentIndex(arguments, L"--capture-window");
    if (captureWindowIndex >= 0 && captureWindowIndex + 2 < static_cast<int>(arguments.size()))
    {
        const auto raw = _wcstoui64(arguments[static_cast<size_t>(captureWindowIndex + 1)].c_str(), nullptr, 0);
        const int result = CaptureWindowImage(reinterpret_cast<HWND>(static_cast<ULONG_PTR>(raw)),
            arguments[static_cast<size_t>(captureWindowIndex + 2)]);
        GdiplusShutdown(g_gdiplusToken);
        return result;
    }

    const int selfTestIndex = ArgumentIndex(arguments, L"--self-test");
    if (selfTestIndex >= 0 && selfTestIndex + 1 < static_cast<int>(arguments.size()))
    {
        const std::wstring root = arguments[static_cast<size_t>(selfTestIndex + 1)];
        EnsureDirectory(root);
        try
        {
            const CaptureResult result = CaptureOnce(root, false);
            WriteSelfTestResult(root, result);
            GdiplusShutdown(g_gdiplusToken);
            return 0;
        }
        catch (...)
        {
            WriteUtf8File(Combine(root, L"self-test-error.txt"), "capture failed\r\n");
            GdiplusShutdown(g_gdiplusToken);
            return 1;
        }
    }

    const int uiSmokeIndex = ArgumentIndex(arguments, L"--ui-smoke");
    const int previewSmokeIndex = ArgumentIndex(arguments, L"--preview-smoke");
    const int shutdownSmokeIndex = ArgumentIndex(arguments, L"--shutdown-smoke");
    const int traySmokeIndex = ArgumentIndex(arguments, L"--tray-smoke");
    const int smokeIndex = uiSmokeIndex >= 0 ? uiSmokeIndex
        : (previewSmokeIndex >= 0 ? previewSmokeIndex
            : (shutdownSmokeIndex >= 0 ? shutdownSmokeIndex : traySmokeIndex));

    g_app.normalMode = smokeIndex < 0;
    g_app.previewSmoke = previewSmokeIndex >= 0;
    g_app.shutdownSmoke = shutdownSmokeIndex >= 0;
    g_app.traySmoke = traySmokeIndex >= 0;
    g_app.settings = LoadSettings();

    // 冒烟测试可以固定配色与语言，方便逐一核对各套外观。
    if (!g_app.normalMode)
    {
        if (HasArgument(arguments, L"--force-light"))
            SetPaletteOverride(1);
        else if (HasArgument(arguments, L"--force-dark"))
            SetPaletteOverride(2);
        if (HasArgument(arguments, L"--force-en"))
            g_app.settings.language = 1;
        else if (HasArgument(arguments, L"--force-zh"))
            g_app.settings.language = 2;
    }
    SetLanguage(static_cast<Language>(g_app.settings.language));

    HANDLE mutex = nullptr;
    if (g_app.normalMode)
    {
        mutex = CreateMutexW(nullptr, FALSE, L"Local\\WindowChronicleLiteNative.SingleInstance");
        if (mutex != nullptr && GetLastError() == ERROR_ALREADY_EXISTS)
        {
            ShowExistingWindow();
            CloseHandle(mutex);
            GdiplusShutdown(g_gdiplusToken);
            return 0;
        }

        EnsureStartupPreference();
        g_app.recordsRoot = Paths().records;
        g_app.session = StartSession();
    }
    else
    {
        if (smokeIndex + 1 >= static_cast<int>(arguments.size()))
        {
            GdiplusShutdown(g_gdiplusToken);
            return 2;
        }
        g_app.recordsRoot = arguments[static_cast<size_t>(smokeIndex + 1)];
        EnsureDirectory(g_app.recordsRoot);
        if (g_app.previewSmoke)
        {
            const auto history = ListHistory(g_app.recordsRoot, 1);
            if (!history.empty())
                g_app.session.lastSnapshotPath = history.front().directoryPath;
        }
        if (g_app.shutdownSmoke)
            g_app.settings.blockEndSession = true;
    }

    if (!RegisterWindowClasses(instance))
    {
        if (mutex) CloseHandle(mutex);
        GdiplusShutdown(g_gdiplusToken);
        return 3;
    }

    // 创建前先按主屏 DPI 缩放默认尺寸，高 DPI 下窗口不会显得过小。
    const UINT initialDpi = DpiForWindowCompat(nullptr);
    HWND window = CreateWindowExW(
        0,
        MainClassName,
        MainWindowTitle,
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        MulDiv(920, static_cast<int>(initialDpi), 96),
        MulDiv(920, static_cast<int>(initialDpi), 96),
        nullptr,
        nullptr,
        instance,
        nullptr);
    if (window == nullptr)
    {
        if (mutex) CloseHandle(mutex);
        GdiplusShutdown(g_gdiplusToken);
        return 4;
    }

    const bool startupLaunch = HasArgument(arguments, L"--startup");
    if (startupLaunch && !g_app.session.previousRunWasUnclean)
    {
        // 开机自启时不弹窗：能收进通知区域就收，否则退回最小化。
        if (g_app.settings.minimizeToTray && g_app.normalMode)
            HideToTray();
        else
            ShowWindow(window, SW_MINIMIZE);
    }
    else
    {
        ShowWindow(window, showCommand);
    }
    UpdateWindow(window);
    if (g_app.session.previousRunWasUnclean)
        PostMessageW(window, ShowRecoveryMessage, TRUE, 0);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    if (mutex) CloseHandle(mutex);
    GdiplusShutdown(g_gdiplusToken);
    return static_cast<int>(message.wParam);
}
