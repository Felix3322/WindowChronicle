#include "WindowChronicleLite.h"

#include <commctrl.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <exception>
#include <memory>
#include <mutex>
#include <sstream>
#include <thread>

#ifdef max
#undef max
#endif
#ifdef min
#undef min
#endif

using namespace Chronicle;
using namespace Gdiplus;

namespace
{
    constexpr wchar_t MainClassName[] = L"WindowChronicleLiteNativeWindow";
    constexpr wchar_t PreviewClassName[] = L"WindowChronicleLitePreviewWindow";

    constexpr UINT CaptureDoneMessage = WM_APP + 1;
    constexpr UINT CaptureFailedMessage = WM_APP + 2;
    constexpr UINT ShowRecoveryMessage = WM_APP + 3;

    constexpr UINT_PTR CaptureTimer = 1;
    constexpr UINT_PTR SmokeTimer = 2;

    constexpr int IdCapture = 100;
    constexpr int IdPause = 101;
    constexpr int IdOpen = 102;
    constexpr int IdPreview = 103;
    constexpr int IdInterval = 104;
    constexpr int IdRetention = 105;
    constexpr int IdStartup = 106;
    constexpr int IdBlockEndSession = 107;

    constexpr int IdPreviewCombo = 200;
    constexpr int IdPreviewDetails = 201;
    constexpr int IdPreviewOpen = 202;
    constexpr int IdPreviewWindowList = 203;
    constexpr int IdPreviewOriginal = 204;

    constexpr COLORREF MainBackground = RGB(24, 24, 27);
    constexpr COLORREF PanelBackground = RGB(34, 34, 38);
    constexpr COLORREF InputBackground = RGB(45, 45, 50);
    constexpr COLORREF PrimaryText = RGB(244, 244, 245);
    constexpr COLORREF SecondaryText = RGB(166, 166, 174);
    constexpr COLORREF AccentBlue = RGB(62, 149, 245);
    constexpr COLORREF StatusGreen = RGB(86, 201, 116);

    struct AppState
    {
        HWND window = nullptr;
        HWND title = nullptr;
        HWND status = nullptr;
        HWND statusDetail = nullptr;
        HWND capture = nullptr;
        HWND pause = nullptr;
        HWND open = nullptr;
        HWND preview = nullptr;
        HWND settingsTitle = nullptr;
        HWND intervalLabel = nullptr;
        HWND interval = nullptr;
        HWND intervalSuffix = nullptr;
        HWND retentionLabel = nullptr;
        HWND retention = nullptr;
        HWND retentionSuffix = nullptr;
        HWND startup = nullptr;
        HWND blockEndSession = nullptr;
        HWND pathLabel = nullptr;
        HWND path = nullptr;
        HFONT normalFont = nullptr;
        HFONT titleFont = nullptr;
        HFONT metricFont = nullptr;
        HBRUSH windowBrush = nullptr;
        HBRUSH panelBrush = nullptr;
        HBRUSH inputBrush = nullptr;
        Settings settings;
        SessionInfo session;
        std::wstring recordsRoot;
        std::wstring lastSnapshot;
        std::atomic<bool> captureRunning{ false };
        bool paused = false;
        bool normalMode = true;
        bool shutdownSmoke = false;
        bool previewSmoke = false;
        bool cleanExitWritten = false;
    };

    struct PreviewTabInfo
    {
        std::wstring displayName;
        std::wstring location;
        std::wstring locationKind;
        bool selected = false;
    };

    struct PreviewWindowInfo
    {
        int index = 0;
        int processId = 0;
        std::wstring title;
        std::wstring processName;
        std::wstring processCommandLine;
        std::wstring windowClass;
        std::wstring screenshotFile;
        std::wstring screenshotStatus;
        bool minimized = false;
        RectRecord bounds;
        std::vector<PreviewTabInfo> explorerTabs;
    };

    struct PreviewRecordInfo
    {
        std::wstring capturedAt;
        std::wstring desktopScreenshot;
        std::vector<PreviewWindowInfo> windows;
    };

    struct PreviewState
    {
        HWND window = nullptr;
        HWND warning = nullptr;
        HWND combo = nullptr;
        HWND summary = nullptr;
        HWND windowHeader = nullptr;
        HWND windowList = nullptr;
        HWND imageHeader = nullptr;
        HWND detailsHeader = nullptr;
        HWND details = nullptr;
        HWND open = nullptr;
        HWND openOriginal = nullptr;
        std::vector<HistoryEntry> entries;
        PreviewRecordInfo record;
        std::wstring selectedDirectory;
        std::wstring currentImagePath;
        std::unique_ptr<Image> image;
        RECT imageArea{};
        int selectedWindow = -1;
        bool recovery = false;
    };

    AppState g_app;
    HWND g_previewWindow = nullptr;
    ULONG_PTR g_gdiplusToken = 0;

    void SetControlFont(HWND control, HFONT font)
    {
        if (control != nullptr && font != nullptr)
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    }

    HWND MakeControl(
        DWORD exStyle,
        const wchar_t* className,
        const wchar_t* text,
        DWORD style,
        int id,
        HWND parent,
        HFONT font)
    {
        HWND control = CreateWindowExW(
            exStyle,
            className,
            text,
            WS_CHILD | WS_VISIBLE | style,
            0,
            0,
            0,
            0,
            parent,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
            GetModuleHandleW(nullptr),
            nullptr);
        SetControlFont(control, font);
        return control;
    }

    std::wstring GetControlText(HWND control)
    {
        const int length = GetWindowTextLengthW(control);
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
        if (end == text.c_str() || *end != L'\0')
            return fallback;
        return static_cast<int>(std::max<long>(minimum, std::min<long>(maximum, parsed)));
    }

    void WriteNumber(HWND edit, int value)
    {
        wchar_t text[32]{};
        _snwprintf_s(text, _TRUNCATE, L"%d", value);
        SetWindowTextW(edit, text);
    }

    std::wstring LastPart(const std::wstring& path)
    {
        const size_t position = path.find_last_of(L"\\/");
        return position == std::wstring::npos ? path : path.substr(position + 1);
    }

    void UpdateRecentSummary(const CaptureResult* result = nullptr)
    {
        if (result != nullptr)
        {
            g_app.lastSnapshot = result->directoryPath;
            std::wstring summary = L"最近记录  " + LastPart(result->directoryPath)
                + L"  ·  " + std::to_wstring(result->windowCount) + L" 窗口"
                + L"  ·  " + std::to_wstring(result->screenshotCount) + L" 截图"
                + L"  ·  " + std::to_wstring(result->explorerTabCount) + L" Tab";
            if (!result->warnings.empty())
                summary += L"  ·  " + std::to_wstring(result->warnings.size()) + L" 项读取受限";
            SetWindowTextW(g_app.statusDetail, summary.c_str());
            return;
        }

        const auto history = ListHistory(g_app.recordsRoot, 1);
        if (history.empty())
        {
            SetWindowTextW(g_app.statusDetail, L"尚无记录，启动后会立即保存一次当前工作现场");
            return;
        }

        g_app.lastSnapshot = history.front().directoryPath;
        SetWindowTextW(g_app.statusDetail, (L"最近记录  " + history.front().displayName).c_str());
    }

    void SetCaptureTimer()
    {
        KillTimer(g_app.window, CaptureTimer);
        if (!g_app.paused && g_app.normalMode)
        {
            const UINT milliseconds = static_cast<UINT>(g_app.settings.intervalMinutes) * 60U * 1000U;
            SetTimer(g_app.window, CaptureTimer, milliseconds, nullptr);
        }
    }

    void SetCapturingUi(bool capturing)
    {
        EnableWindow(g_app.capture, !capturing && !g_app.paused);
        SetWindowTextW(g_app.status, capturing ? L"● 正在记录" : (g_app.paused ? L"● 已暂停" : L"● 运行中"));
        if (capturing)
            SetWindowTextW(g_app.statusDetail, L"正在保存当前工作现场…");
        else if (g_app.paused)
            SetWindowTextW(g_app.statusDetail, L"定时记录已暂停");
        else if (GetWindowTextLengthW(g_app.statusDetail) == 0)
            SetWindowTextW(g_app.statusDetail, (L"每 " + std::to_wstring(g_app.settings.intervalMinutes) + L" 分钟自动记录").c_str());
    }

    void RequestCapture()
    {
        if (g_app.paused || g_app.captureRunning.exchange(true))
            return;

        SetCapturingUi(true);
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
                auto message = std::make_unique<std::wstring>(L"记录失败：" + FromUtf8(error.what()));
                PostMessageW(target, CaptureFailedMessage, 0, reinterpret_cast<LPARAM>(message.release()));
            }
            catch (...)
            {
                auto message = std::make_unique<std::wstring>(L"记录失败：未知错误");
                PostMessageW(target, CaptureFailedMessage, 0, reinterpret_cast<LPARAM>(message.release()));
            }
        }).detach();
    }

    void ApplyShutdownProtection()
    {
        ShutdownBlockReasonDestroy(g_app.window);
        if (g_app.settings.blockEndSession)
            ShutdownBlockReasonCreate(g_app.window, L"窗口足迹正在保护当前工作现场。请先关闭此开关。 ");
    }

    bool ParseJsonString(const std::wstring& json, size_t& position, std::wstring& value)
    {
        value.clear();
        if (position >= json.size() || json[position] != L'"')
            return false;
        ++position;
        while (position < json.size())
        {
            wchar_t ch = json[position++];
            if (ch == L'"')
                return true;
            if (ch != L'\\')
            {
                value.push_back(ch);
                continue;
            }
            if (position >= json.size())
                return false;
            const wchar_t escaped = json[position++];
            switch (escaped)
            {
            case L'"': value.push_back(L'"'); break;
            case L'\\': value.push_back(L'\\'); break;
            case L'/': value.push_back(L'/'); break;
            case L'b': value.push_back(L'\b'); break;
            case L'f': value.push_back(L'\f'); break;
            case L'n': value.push_back(L'\n'); break;
            case L'r': value.push_back(L'\r'); break;
            case L't': value.push_back(L'\t'); break;
            case L'u':
            {
                if (position + 4 > json.size()) return false;
                unsigned code = 0;
                for (int index = 0; index < 4; ++index)
                {
                    const wchar_t digit = json[position++];
                    code <<= 4;
                    if (digit >= L'0' && digit <= L'9') code += digit - L'0';
                    else if (digit >= L'a' && digit <= L'f') code += digit - L'a' + 10;
                    else if (digit >= L'A' && digit <= L'F') code += digit - L'A' + 10;
                    else return false;
                }
                value.push_back(static_cast<wchar_t>(code));
                break;
            }
            default: value.push_back(escaped); break;
            }
        }
        return false;
    }

    size_t FindJsonValue(const std::wstring& json, const std::wstring& key)
    {
        int objectDepth = 0;
        int arrayDepth = 0;
        size_t position = 0;
        while (position < json.size())
        {
            const wchar_t ch = json[position];
            if (ch == L'{') { ++objectDepth; ++position; continue; }
            if (ch == L'}') { --objectDepth; ++position; continue; }
            if (ch == L'[') { ++arrayDepth; ++position; continue; }
            if (ch == L']') { --arrayDepth; ++position; continue; }
            if (ch != L'"') { ++position; continue; }

            std::wstring token;
            if (!ParseJsonString(json, position, token))
                return std::wstring::npos;
            size_t after = position;
            while (after < json.size() && iswspace(json[after])) ++after;
            if (objectDepth == 1 && arrayDepth == 0 && token == key && after < json.size() && json[after] == L':')
            {
                ++after;
                while (after < json.size() && iswspace(json[after])) ++after;
                return after;
            }
        }
        return std::wstring::npos;
    }

    std::wstring JsonStringField(const std::wstring& json, const wchar_t* key)
    {
        size_t position = FindJsonValue(json, key);
        std::wstring value;
        if (position != std::wstring::npos)
            ParseJsonString(json, position, value);
        return value;
    }

    int JsonIntField(const std::wstring& json, const wchar_t* key)
    {
        const size_t position = FindJsonValue(json, key);
        if (position == std::wstring::npos) return 0;
        return static_cast<int>(wcstol(json.c_str() + position, nullptr, 10));
    }

    bool JsonBoolField(const std::wstring& json, const wchar_t* key)
    {
        const size_t position = FindJsonValue(json, key);
        return position != std::wstring::npos && json.compare(position, 4, L"true") == 0;
    }

    std::wstring JsonCompositeField(const std::wstring& json, const wchar_t* key, wchar_t open, wchar_t close)
    {
        const size_t start = FindJsonValue(json, key);
        if (start == std::wstring::npos || start >= json.size() || json[start] != open)
            return L"";
        int depth = 0;
        bool inString = false;
        bool escaped = false;
        for (size_t position = start; position < json.size(); ++position)
        {
            const wchar_t ch = json[position];
            if (inString)
            {
                if (escaped) escaped = false;
                else if (ch == L'\\') escaped = true;
                else if (ch == L'"') inString = false;
                continue;
            }
            if (ch == L'"') { inString = true; continue; }
            if (ch == open) ++depth;
            else if (ch == close && --depth == 0)
                return json.substr(start, position - start + 1);
        }
        return L"";
    }

    std::vector<std::wstring> JsonObjectItems(const std::wstring& array)
    {
        std::vector<std::wstring> items;
        int depth = 0;
        bool inString = false;
        bool escaped = false;
        size_t itemStart = std::wstring::npos;
        for (size_t position = 0; position < array.size(); ++position)
        {
            const wchar_t ch = array[position];
            if (inString)
            {
                if (escaped) escaped = false;
                else if (ch == L'\\') escaped = true;
                else if (ch == L'"') inString = false;
                continue;
            }
            if (ch == L'"') { inString = true; continue; }
            if (ch == L'{')
            {
                if (depth++ == 0) itemStart = position;
            }
            else if (ch == L'}' && depth > 0 && --depth == 0 && itemStart != std::wstring::npos)
            {
                items.push_back(array.substr(itemStart, position - itemStart + 1));
                itemStart = std::wstring::npos;
            }
        }
        return items;
    }

    PreviewRecordInfo ParsePreviewRecord(const std::wstring& directory)
    {
        PreviewRecordInfo record;
        const std::wstring json = ReadUtf8File(Combine(directory, L"snapshot.json"));
        if (json.empty())
            return record;
        record.capturedAt = JsonStringField(json, L"CapturedAtLocal");
        record.desktopScreenshot = JsonStringField(json, L"FullDesktopScreenshot");
        const std::wstring windowsArray = JsonCompositeField(json, L"Windows", L'[', L']');
        for (const auto& object : JsonObjectItems(windowsArray))
        {
            PreviewWindowInfo item;
            item.index = JsonIntField(object, L"Index");
            item.processId = JsonIntField(object, L"ProcessId");
            item.title = JsonStringField(object, L"Title");
            item.processName = JsonStringField(object, L"ProcessName");
            item.processCommandLine = JsonStringField(object, L"ProcessCommandLine");
            item.windowClass = JsonStringField(object, L"WindowClass");
            item.screenshotFile = JsonStringField(object, L"ScreenshotFile");
            item.screenshotStatus = JsonStringField(object, L"ScreenshotStatus");
            item.minimized = JsonBoolField(object, L"IsMinimized");
            const std::wstring bounds = JsonCompositeField(object, L"Bounds", L'{', L'}');
            item.bounds.x = JsonIntField(bounds, L"X");
            item.bounds.y = JsonIntField(bounds, L"Y");
            item.bounds.width = JsonIntField(bounds, L"Width");
            item.bounds.height = JsonIntField(bounds, L"Height");
            const std::wstring tabs = JsonCompositeField(object, L"ExplorerTabs", L'[', L']');
            for (const auto& tabObject : JsonObjectItems(tabs))
            {
                PreviewTabInfo tab;
                tab.displayName = JsonStringField(tabObject, L"DisplayName");
                tab.location = JsonStringField(tabObject, L"Location");
                tab.locationKind = JsonStringField(tabObject, L"LocationKind");
                tab.selected = JsonBoolField(tabObject, L"IsSelected");
                item.explorerTabs.push_back(std::move(tab));
            }
            record.windows.push_back(std::move(item));
        }
        return record;
    }

    std::wstring SingleLine(std::wstring value)
    {
        std::replace(value.begin(), value.end(), L'\r', L' ');
        std::replace(value.begin(), value.end(), L'\n', L' ');
        if (value.size() > 76) value = value.substr(0, 73) + L"…";
        return value;
    }

    std::wstring PreviewImagePath(const PreviewState* state, const std::wstring& relative)
    {
        if (relative.empty()) return L"";
        std::wstring normalized = relative;
        std::replace(normalized.begin(), normalized.end(), L'/', L'\\');
        return Combine(state->selectedDirectory, normalized);
    }

    void LoadPreviewImage(PreviewState* state, const std::wstring& path)
    {
        state->currentImagePath.clear();
        state->image.reset();
        if (FileExists(path))
        {
            auto image = std::make_unique<Image>(path.c_str());
            if (image->GetLastStatus() == Ok)
            {
                state->currentImagePath = path;
                state->image = std::move(image);
            }
        }
        EnableWindow(state->openOriginal, !state->currentImagePath.empty());
    }

    void LoadPreviewSelection(PreviewState* state, int listIndex)
    {
        if (state == nullptr) return;
        std::wstringstream details;
        if (listIndex <= 0)
        {
            state->selectedWindow = -1;
            SetWindowTextW(state->imageHeader, L"全桌面");
            LoadPreviewImage(state, PreviewImagePath(state, state->record.desktopScreenshot));
            size_t screenshots = state->record.desktopScreenshot.empty() ? 0 : 1;
            size_t tabs = 0;
            for (const auto& item : state->record.windows)
            {
                if (!item.screenshotFile.empty()) ++screenshots;
                tabs += item.explorerTabs.size();
            }
            details << L"记录时间\r\n" << (state->record.capturedAt.empty() ? L"未知" : state->record.capturedAt)
                << L"\r\n\r\n窗口\r\n" << state->record.windows.size()
                << L"\r\n\r\n截图\r\n" << screenshots
                << L"\r\n\r\nExplorer Tab\r\n" << tabs;
        }
        else
        {
            const int windowIndex = listIndex - 1;
            if (windowIndex < 0 || windowIndex >= static_cast<int>(state->record.windows.size())) return;
            state->selectedWindow = windowIndex;
            const auto& item = state->record.windows[static_cast<size_t>(windowIndex)];
            SetWindowTextW(state->imageHeader, item.title.empty() ? item.processName.c_str() : item.title.c_str());
            LoadPreviewImage(state, PreviewImagePath(state, item.screenshotFile));
            details << L"标题\r\n" << (item.title.empty() ? L"（无标题）" : item.title)
                << L"\r\n\r\n进程\r\n" << item.processName << L"  ·  PID " << item.processId
                << L"\r\n\r\n命令行\r\n" << (item.processCommandLine.empty() ? L"不可读取" : item.processCommandLine)
                << L"\r\n\r\n窗口类\r\n" << item.windowClass
                << L"\r\n\r\n位置\r\n" << item.bounds.x << L", " << item.bounds.y << L"  ·  "
                << item.bounds.width << L" × " << item.bounds.height
                << (item.minimized ? L"  ·  已最小化" : L"")
                << L"\r\n\r\n截图状态\r\n" << item.screenshotStatus;
            if (!item.explorerTabs.empty())
            {
                details << L"\r\n\r\nExplorer Tab";
                for (const auto& tab : item.explorerTabs)
                    details << L"\r\n" << (tab.selected ? L"● " : L"○ ")
                        << (tab.displayName.empty() ? L"未命名" : tab.displayName)
                        << L"\r\n   " << (tab.location.empty() ? L"路径不可读取" : tab.location);
            }
        }
        SetWindowTextW(state->details, details.str().c_str());
        InvalidateRect(state->window, &state->imageArea, TRUE);
    }

    void LoadPreviewEntry(PreviewState* state, int index)
    {
        if (state == nullptr || index < 0 || index >= static_cast<int>(state->entries.size()))
            return;
        state->selectedDirectory = state->entries[static_cast<size_t>(index)].directoryPath;
        state->record = ParsePreviewRecord(state->selectedDirectory);
        if (state->record.desktopScreenshot.empty() && FileExists(Combine(state->selectedDirectory, L"desktop-full.jpg")))
            state->record.desktopScreenshot = L"desktop-full.jpg";

        SendMessageW(state->windowList, LB_RESETCONTENT, 0, 0);
        SendMessageW(state->windowList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"全桌面"));
        for (const auto& item : state->record.windows)
        {
            wchar_t number[16]{};
            swprintf_s(number, L"%02d", item.index);
            const std::wstring label = std::wstring(number) + L"  " + item.processName +
                (item.title.empty() ? L"" : L"  ·  " + SingleLine(item.title));
            SendMessageW(state->windowList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        SendMessageW(state->windowList, LB_SETHORIZONTALEXTENT, 760, 0);
        SendMessageW(state->windowList, LB_SETCURSEL, 0, 0);

        size_t tabs = 0;
        for (const auto& item : state->record.windows) tabs += item.explorerTabs.size();
        const std::wstring summary = (state->record.capturedAt.empty() ? state->entries[static_cast<size_t>(index)].displayName : state->record.capturedAt)
            + L"  ·  " + std::to_wstring(state->record.windows.size()) + L" 个窗口  ·  "
            + std::to_wstring(tabs) + L" 个 Explorer Tab";
        SetWindowTextW(state->summary, summary.c_str());
        LoadPreviewSelection(state, 0);
    }

    void LayoutPreview(HWND window, PreviewState* state)
    {
        if (state == nullptr) return;
        RECT client{};
        GetClientRect(window, &client);
        const int width = client.right;
        const int height = client.bottom;
        const int margin = 18;
        const int gap = 12;
        int y = 16;
        if (state->warning != nullptr)
        {
            MoveWindow(state->warning, margin, y, width - margin * 2, 28, TRUE);
            y += 34;
        }

        const int buttonWidth = 104;
        MoveWindow(state->combo, margin, y, width - margin * 2 - buttonWidth * 2 - gap * 2, 300, TRUE);
        MoveWindow(state->openOriginal, width - margin - buttonWidth * 2 - gap, y, buttonWidth, 28, TRUE);
        MoveWindow(state->open, width - margin - buttonWidth, y, buttonWidth, 28, TRUE);
        MoveWindow(state->summary, margin, y + 36, width - margin * 2, 24, TRUE);

        const int bodyTop = y + 70;
        const int headerHeight = 24;
        const int leftWidth = std::min(290, std::max(230, width / 4));
        const int rightWidth = std::min(350, std::max(300, width / 4));
        const int centerLeft = margin + leftWidth + gap;
        const int centerRight = width - margin - rightWidth - gap;
        MoveWindow(state->windowHeader, margin, bodyTop, leftWidth, headerHeight, TRUE);
        MoveWindow(state->windowList, margin, bodyTop + headerHeight, leftWidth, height - bodyTop - headerHeight - margin, TRUE);
        MoveWindow(state->imageHeader, centerLeft, bodyTop, std::max(100, centerRight - centerLeft), headerHeight, TRUE);
        state->imageArea = { centerLeft, bodyTop + headerHeight, centerRight, height - margin };
        MoveWindow(state->detailsHeader, centerRight + gap, bodyTop, rightWidth, headerHeight, TRUE);
        MoveWindow(state->details, centerRight + gap, bodyTop + headerHeight, rightWidth,
            height - bodyTop - headerHeight - margin, TRUE);
    }

    void PaintPreview(HWND window, PreviewState* state)
    {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        HBRUSH background = CreateSolidBrush(RGB(20, 20, 20));
        FillRect(dc, &state->imageArea, background);
        DeleteObject(background);
        FrameRect(dc, &state->imageArea, static_cast<HBRUSH>(GetStockObject(GRAY_BRUSH)));
        if (state->image)
        {
            const UINT sourceWidth = state->image->GetWidth();
            const UINT sourceHeight = state->image->GetHeight();
            const int availableWidth = std::max(1L, state->imageArea.right - state->imageArea.left - 4);
            const int availableHeight = std::max(1L, state->imageArea.bottom - state->imageArea.top - 4);
            const double scale = std::min(static_cast<double>(availableWidth) / std::max<UINT>(1, sourceWidth),
                static_cast<double>(availableHeight) / std::max<UINT>(1, sourceHeight));
            const int drawWidth = static_cast<int>(sourceWidth * scale);
            const int drawHeight = static_cast<int>(sourceHeight * scale);
            const int x = state->imageArea.left + (availableWidth - drawWidth) / 2 + 2;
            const int y = state->imageArea.top + (availableHeight - drawHeight) / 2 + 2;
            Graphics graphics(dc);
            graphics.SetInterpolationMode(InterpolationModeHighQualityBicubic);
            graphics.DrawImage(state->image.get(), x, y, drawWidth, drawHeight);
        }
        else
        {
            RECT textArea = state->imageArea;
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(215, 215, 215));
            DrawTextW(dc, L"该项目没有可用截图", -1, &textArea, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        EndPaint(window, &paint);
    }

    LRESULT CALLBACK PreviewWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        auto* state = reinterpret_cast<PreviewState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        switch (message)
        {
        case WM_NCCREATE:
        {
            auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
            state = static_cast<PreviewState*>(create->lpCreateParams);
            state->window = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
            return TRUE;
        }
        case WM_CREATE:
        {
            state->warning = state->recovery
                ? MakeControl(0, WC_STATICW, L"上次运行未正常结束，已打开最近保存的工作现场。", SS_LEFT, 0, window, g_app.metricFont)
                : nullptr;
            state->combo = MakeControl(0, WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL, IdPreviewCombo, window, g_app.normalFont);
            state->openOriginal = MakeControl(0, WC_BUTTONW, L"查看原图", BS_PUSHBUTTON, IdPreviewOriginal, window, g_app.normalFont);
            state->open = MakeControl(0, WC_BUTTONW, L"打开目录", BS_PUSHBUTTON, IdPreviewOpen, window, g_app.normalFont);
            state->summary = MakeControl(0, WC_STATICW, L"", SS_LEFT, 0, window, g_app.normalFont);
            state->windowHeader = MakeControl(0, WC_STATICW, L"窗口", SS_LEFT, 0, window, g_app.metricFont);
            state->windowList = MakeControl(WS_EX_CLIENTEDGE, WC_LISTBOXW, L"", LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | WS_VSCROLL | WS_HSCROLL,
                IdPreviewWindowList, window, g_app.normalFont);
            state->imageHeader = MakeControl(0, WC_STATICW, L"全桌面", SS_LEFT | SS_ENDELLIPSIS, 0, window, g_app.metricFont);
            state->detailsHeader = MakeControl(0, WC_STATICW, L"详情", SS_LEFT, 0, window, g_app.metricFont);
            state->details = MakeControl(WS_EX_CLIENTEDGE, WC_EDITW, L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL,
                IdPreviewDetails, window, g_app.normalFont);

            int selection = 0;
            for (size_t index = 0; index < state->entries.size(); ++index)
            {
                SendMessageW(state->combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(state->entries[index].displayName.c_str()));
                if (!state->selectedDirectory.empty() && _wcsicmp(state->selectedDirectory.c_str(), state->entries[index].directoryPath.c_str()) == 0)
                    selection = static_cast<int>(index);
            }
            SendMessageW(state->combo, CB_SETCURSEL, selection, 0);
            LayoutPreview(window, state);
            LoadPreviewEntry(state, selection);
            return 0;
        }
        case WM_GETMINMAXINFO:
        {
            auto* limits = reinterpret_cast<MINMAXINFO*>(lParam);
            limits->ptMinTrackSize.x = 920;
            limits->ptMinTrackSize.y = 580;
            return 0;
        }
        case WM_SIZE:
            LayoutPreview(window, state);
            InvalidateRect(window, nullptr, TRUE);
            return 0;
        case WM_COMMAND:
            if (LOWORD(wParam) == IdPreviewCombo && HIWORD(wParam) == CBN_SELCHANGE)
            {
                LoadPreviewEntry(state, static_cast<int>(SendMessageW(state->combo, CB_GETCURSEL, 0, 0)));
                return 0;
            }
            if (LOWORD(wParam) == IdPreviewWindowList && (HIWORD(wParam) == LBN_SELCHANGE || HIWORD(wParam) == LBN_DBLCLK))
            {
                LoadPreviewSelection(state, static_cast<int>(SendMessageW(state->windowList, LB_GETCURSEL, 0, 0)));
                return 0;
            }
            if (LOWORD(wParam) == IdPreviewOpen && HIWORD(wParam) == BN_CLICKED)
            {
                if (!state->selectedDirectory.empty()) OpenFolder(state->selectedDirectory);
                return 0;
            }
            if (LOWORD(wParam) == IdPreviewOriginal && HIWORD(wParam) == BN_CLICKED)
            {
                if (!state->currentImagePath.empty())
                    ShellExecuteW(nullptr, L"open", state->currentImagePath.c_str(), nullptr, state->selectedDirectory.c_str(), SW_SHOWNORMAL);
                return 0;
            }
            break;
        case WM_PAINT:
            PaintPreview(window, state);
            return 0;
        case WM_CLOSE:
            DestroyWindow(window);
            return 0;
        case WM_NCDESTROY:
            if (g_previewWindow == window) g_previewWindow = nullptr;
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            delete state;
            return 0;
        }
        return DefWindowProcW(window, message, wParam, lParam);
    }

    void ShowPreview(bool recovery, const std::wstring& requestedDirectory)
    {
        if (g_previewWindow != nullptr)
        {
            ShowWindow(g_previewWindow, SW_RESTORE);
            SetForegroundWindow(g_previewWindow);
            return;
        }
        auto entries = ListHistory(g_app.recordsRoot, 200);
        if (!requestedDirectory.empty() && DirectoryExists(requestedDirectory))
        {
            const auto found = std::find_if(entries.begin(), entries.end(), [&](const HistoryEntry& entry)
            {
                return _wcsicmp(entry.directoryPath.c_str(), requestedDirectory.c_str()) == 0;
            });
            if (found == entries.end()) entries.insert(entries.begin(), HistoryEntry{ requestedDirectory, LastPart(requestedDirectory) });
        }
        if (entries.empty())
        {
            MessageBoxW(g_app.window, L"还没有可预览的记录。", L"窗口足迹 Lite", MB_OK | MB_ICONINFORMATION);
            return;
        }
        auto state = std::make_unique<PreviewState>();
        state->entries = std::move(entries);
        state->selectedDirectory = requestedDirectory;
        state->recovery = recovery;
        g_previewWindow = CreateWindowExW(WS_EX_APPWINDOW, PreviewClassName,
            recovery ? L"恢复工作现场" : L"记录浏览器", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
            CW_USEDEFAULT, CW_USEDEFAULT, 1180, 740, g_app.window, nullptr, GetModuleHandleW(nullptr), state.get());
        if (g_previewWindow != nullptr)
        {
            state.release();
            SetWindowTextW(g_previewWindow, recovery ? L"恢复工作现场" : L"记录浏览器");
            ShowWindow(g_previewWindow, SW_SHOW);
            SetForegroundWindow(g_previewWindow);
        }
    }

    void LayoutMain(HWND window)
    {
        RECT client{};
        GetClientRect(window, &client);
        const int width = client.right - client.left;
        const int margin = 20;
        const int innerWidth = width - margin * 2;

        MoveWindow(g_app.title, margin + 2, 16, 260, 34, TRUE);
        MoveWindow(g_app.status, margin + 2, 58, 112, 24, TRUE);
        MoveWindow(g_app.statusDetail, margin + 124, 58, std::max(180, innerWidth - 124), 24, TRUE);

        int buttonX = width - margin;
        const int buttonY = 17;
        buttonX -= 90; MoveWindow(g_app.open, buttonX, buttonY, 90, 36, TRUE);
        buttonX -= 82; MoveWindow(g_app.preview, buttonX, buttonY, 74, 36, TRUE);
        buttonX -= 82; MoveWindow(g_app.pause, buttonX, buttonY, 74, 36, TRUE);
        buttonX -= 104; MoveWindow(g_app.capture, buttonX, buttonY, 96, 36, TRUE);

        const int panelLeft = margin + 18;
        const int half = width / 2;
        MoveWindow(g_app.settingsTitle, panelLeft, 110, 140, 24, TRUE);
        MoveWindow(g_app.intervalLabel, panelLeft, 151, 76, 26, TRUE);
        MoveWindow(g_app.interval, panelLeft + 82, 146, 68, 31, TRUE);
        MoveWindow(g_app.intervalSuffix, panelLeft + 160, 151, 52, 26, TRUE);
        MoveWindow(g_app.retentionLabel, half, 151, 76, 26, TRUE);
        MoveWindow(g_app.retention, half + 82, 146, 68, 31, TRUE);
        MoveWindow(g_app.retentionSuffix, half + 160, 151, 142, 26, TRUE);
        MoveWindow(g_app.startup, panelLeft, 193, 230, 32, TRUE);
        MoveWindow(g_app.blockEndSession, half, 193, std::max(220, width - half - 38), 32, TRUE);
        MoveWindow(g_app.pathLabel, panelLeft, 262, 120, 24, TRUE);
        MoveWindow(g_app.path, panelLeft, 290, width - panelLeft * 2, 31, TRUE);

        InvalidateRect(window, nullptr, TRUE);
    }

    void CreateMainControls(HWND window)
    {
        NONCLIENTMETRICSW metrics{ sizeof(metrics) };
        SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0);
        g_app.normalFont = CreateFontIndirectW(&metrics.lfMessageFont);
        LOGFONTW titleLog = metrics.lfMessageFont;
        titleLog.lfHeight = -24;
        titleLog.lfWeight = FW_SEMIBOLD;
        g_app.titleFont = CreateFontIndirectW(&titleLog);
        LOGFONTW metricLog = metrics.lfMessageFont;
        metricLog.lfHeight = -15;
        metricLog.lfWeight = FW_SEMIBOLD;
        g_app.metricFont = CreateFontIndirectW(&metricLog);

        g_app.windowBrush = CreateSolidBrush(MainBackground);
        g_app.panelBrush = CreateSolidBrush(PanelBackground);
        g_app.inputBrush = CreateSolidBrush(InputBackground);

        g_app.title = MakeControl(0, WC_STATICW, L"窗口足迹 Lite", SS_LEFT, 0, window, g_app.titleFont);
        g_app.status = MakeControl(0, WC_STATICW, L"● 运行中", SS_LEFT, 0, window, g_app.metricFont);
        g_app.statusDetail = MakeControl(0, WC_STATICW, L"", SS_LEFT, 0, window, g_app.normalFont);
        g_app.capture = MakeControl(0, WC_BUTTONW, L"立即记录", BS_OWNERDRAW | WS_TABSTOP, IdCapture, window, g_app.normalFont);
        g_app.pause = MakeControl(0, WC_BUTTONW, L"暂停", BS_OWNERDRAW | WS_TABSTOP, IdPause, window, g_app.normalFont);
        g_app.open = MakeControl(0, WC_BUTTONW, L"打开目录", BS_OWNERDRAW | WS_TABSTOP, IdOpen, window, g_app.normalFont);
        g_app.preview = MakeControl(0, WC_BUTTONW, L"预览", BS_OWNERDRAW | WS_TABSTOP, IdPreview, window, g_app.normalFont);

        g_app.settingsTitle = MakeControl(0, WC_STATICW, L"记录设置", SS_LEFT, 0, window, g_app.metricFont);
        g_app.intervalLabel = MakeControl(0, WC_STATICW, L"记录频率", SS_LEFT, 0, window, g_app.normalFont);
        g_app.interval = MakeControl(0, WC_EDITW, L"", ES_NUMBER | ES_AUTOHSCROLL | WS_BORDER, IdInterval, window, g_app.normalFont);
        g_app.intervalSuffix = MakeControl(0, WC_STATICW, L"分钟", SS_LEFT, 0, window, g_app.normalFont);

        g_app.retentionLabel = MakeControl(0, WC_STATICW, L"自动清理", SS_LEFT, 0, window, g_app.normalFont);
        g_app.retention = MakeControl(0, WC_EDITW, L"", ES_NUMBER | ES_AUTOHSCROLL | WS_BORDER, IdRetention, window, g_app.normalFont);
        g_app.retentionSuffix = MakeControl(0, WC_STATICW, L"天（0 表示永久）", SS_LEFT, 0, window, g_app.normalFont);

        g_app.startup = MakeControl(0, WC_BUTTONW, L"登录后自动启动", BS_OWNERDRAW | WS_TABSTOP, IdStartup, window, g_app.normalFont);
        g_app.blockEndSession = MakeControl(0, WC_BUTTONW, L"阻止关机、重启和注销", BS_OWNERDRAW | WS_TABSTOP, IdBlockEndSession, window, g_app.normalFont);
        g_app.pathLabel = MakeControl(0, WC_STATICW, L"记录位置", SS_LEFT, 0, window, g_app.normalFont);
        g_app.path = MakeControl(0, WC_EDITW, g_app.recordsRoot.c_str(), ES_READONLY | ES_AUTOHSCROLL | WS_BORDER, 0, window, g_app.normalFont);

        WriteNumber(g_app.interval, g_app.settings.intervalMinutes);
        WriteNumber(g_app.retention, g_app.settings.retentionDays);
        Button_SetCheck(g_app.startup, IsStartupEnabled() ? BST_CHECKED : BST_UNCHECKED);
        Button_SetCheck(g_app.blockEndSession, g_app.settings.blockEndSession ? BST_CHECKED : BST_UNCHECKED);
        SetCapturingUi(false);
        UpdateRecentSummary();
        LayoutMain(window);
    }

    void SaveEditSetting(int id)
    {
        if (id == IdInterval)
        {
            const int value = ReadNumber(g_app.interval, 1, 1440, g_app.settings.intervalMinutes);
            g_app.settings.intervalMinutes = value;
            WriteNumber(g_app.interval, value);
            if (g_app.normalMode)
                SaveInterval(value);
            SetCaptureTimer();
            SetCapturingUi(false);
            UpdateRecentSummary();
        }
        else if (id == IdRetention)
        {
            const int value = ReadNumber(g_app.retention, 0, 3650, g_app.settings.retentionDays);
            g_app.settings.retentionDays = value;
            WriteNumber(g_app.retention, value);
            if (g_app.normalMode)
                SaveRetention(value);
        }
    }

    void FinishSmokeTest()
    {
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
            if (g_app.previewSmoke && g_previewWindow != nullptr)
            {
                auto* preview = reinterpret_cast<PreviewState*>(GetWindowLongPtrW(g_previewWindow, GWLP_USERDATA));
                if (preview != nullptr)
                {
                    if (!preview->record.windows.empty())
                    {
                        int smokeSelection = 1;
                        for (size_t index = 0; index < preview->record.windows.size(); ++index)
                        {
                            if (!preview->record.windows[index].explorerTabs.empty())
                            {
                                smokeSelection = static_cast<int>(index) + 1;
                                break;
                            }
                        }
                        SendMessageW(preview->windowList, LB_SETCURSEL, smokeSelection, 0);
                        LoadPreviewSelection(preview, smokeSelection);
                        UpdateWindow(g_previewWindow);
                    }
                    std::ostringstream layout;
                    layout << "record-count=" << preview->entries.size()
                        << "\r\nwindow-items=" << SendMessageW(preview->windowList, LB_GETCOUNT, 0, 0)
                        << "\r\nselected-window=" << preview->selectedWindow
                        << "\r\nselected-image=" << (!preview->currentImagePath.empty())
                        << "\r\nraw-windows-text=false\r\n";
                    WriteUtf8File(Combine(g_app.recordsRoot, L"preview-smoke-layout.txt"), layout.str());
                }
            }
            const HWND capturedWindow = g_app.previewSmoke && g_previewWindow != nullptr ? g_previewWindow : g_app.window;
            CaptureWindowImage(capturedWindow, Combine(g_app.recordsRoot, g_app.previewSmoke ? L"preview-smoke.jpg" : L"ui-smoke.jpg"));
            WriteUtf8File(Combine(g_app.recordsRoot, g_app.previewSmoke ? L"preview-smoke-ok.txt" : L"ui-smoke-ok.txt"), "ok\r\n");
        }
        DestroyWindow(g_app.window);
    }

    void DrawRoundedBox(HDC dc, const RECT& rectangle, COLORREF fill, COLORREF outline, int radius)
    {
        HBRUSH brush = CreateSolidBrush(fill);
        HPEN pen = CreatePen(PS_SOLID, 1, outline);
        HGDIOBJ oldBrush = SelectObject(dc, brush);
        HGDIOBJ oldPen = SelectObject(dc, pen);
        RoundRect(dc, rectangle.left, rectangle.top, rectangle.right, rectangle.bottom, radius, radius);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(brush);
        DeleteObject(pen);
    }

    void DrawOwnerControl(const DRAWITEMSTRUCT* item)
    {
        if (item == nullptr)
            return;

        const bool isToggle = item->CtlID == IdStartup || item->CtlID == IdBlockEndSession;
        const bool disabled = (item->itemState & ODS_DISABLED) != 0;
        const bool pressed = (item->itemState & ODS_SELECTED) != 0;
        RECT bounds = item->rcItem;
        SetBkMode(item->hDC, TRANSPARENT);

        wchar_t text[128]{};
        GetWindowTextW(item->hwndItem, text, _countof(text));

        if (isToggle)
        {
            FillRect(item->hDC, &bounds, g_app.panelBrush);
            const bool checked = Button_GetCheck(item->hwndItem) == BST_CHECKED;
            const int trackTop = bounds.top + (bounds.bottom - bounds.top - 20) / 2;
            RECT track{ bounds.left + 2, trackTop, bounds.left + 40, trackTop + 20 };
            DrawRoundedBox(item->hDC, track,
                checked ? AccentBlue : RGB(79, 79, 86),
                checked ? AccentBlue : RGB(92, 92, 99), 20);

            const int knobLeft = checked ? track.right - 18 : track.left + 2;
            HBRUSH knob = CreateSolidBrush(RGB(250, 250, 250));
            HGDIOBJ oldBrush = SelectObject(item->hDC, knob);
            HGDIOBJ oldPen = SelectObject(item->hDC, GetStockObject(NULL_PEN));
            Ellipse(item->hDC, knobLeft, track.top + 2, knobLeft + 16, track.bottom - 2);
            SelectObject(item->hDC, oldPen);
            SelectObject(item->hDC, oldBrush);
            DeleteObject(knob);

            RECT textRect{ bounds.left + 52, bounds.top, bounds.right, bounds.bottom };
            SetTextColor(item->hDC, disabled ? RGB(110, 110, 116) : PrimaryText);
            DrawTextW(item->hDC, text, -1, &textRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            return;
        }

        COLORREF fill = item->CtlID == IdCapture ? AccentBlue : RGB(46, 46, 51);
        COLORREF outline = item->CtlID == IdCapture ? AccentBlue : RGB(62, 62, 68);
        if (pressed)
            fill = item->CtlID == IdCapture ? RGB(42, 126, 218) : RGB(38, 38, 43);
        if (disabled)
        {
            fill = RGB(42, 42, 46);
            outline = RGB(50, 50, 54);
        }
        DrawRoundedBox(item->hDC, bounds, fill, outline, 10);
        SetTextColor(item->hDC, disabled ? RGB(120, 120, 126) : PrimaryText);
        DrawTextW(item->hDC, text, -1, &bounds, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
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
            if (g_app.normalMode)
                RequestCapture();
            if (g_app.previewSmoke)
                PostMessageW(window, ShowRecoveryMessage, FALSE, 0);
            if (!g_app.normalMode)
                SetTimer(window, SmokeTimer, g_app.previewSmoke ? 4500 : 1200, nullptr);
            return 0;
        case WM_SIZE:
            LayoutMain(window);
            return 0;
        case WM_GETMINMAXINFO:
        {
            auto* limits = reinterpret_cast<MINMAXINFO*>(lParam);
            limits->ptMinTrackSize.x = 780;
            limits->ptMinTrackSize.y = 410;
            return 0;
        }
        case WM_ERASEBKGND:
        {
            RECT client{};
            GetClientRect(window, &client);
            FillRect(reinterpret_cast<HDC>(wParam), &client, g_app.windowBrush ? g_app.windowBrush : reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            return 1;
        }
        case WM_PAINT:
        {
            PAINTSTRUCT paint{};
            HDC dc = BeginPaint(window, &paint);
            RECT client{};
            GetClientRect(window, &client);
            FillRect(dc, &client, g_app.windowBrush);
            RECT settingsPanel{ 20, 96, client.right - 20, 238 };
            RECT pathPanel{ 20, 248, client.right - 20, client.bottom - 20 };
            DrawRoundedBox(dc, settingsPanel, PanelBackground, PanelBackground, 16);
            DrawRoundedBox(dc, pathPanel, PanelBackground, PanelBackground, 16);
            EndPaint(window, &paint);
            return 0;
        }
        case WM_DRAWITEM:
            DrawOwnerControl(reinterpret_cast<DRAWITEMSTRUCT*>(lParam));
            return TRUE;
        case WM_CTLCOLORSTATIC:
        {
            HDC dc = reinterpret_cast<HDC>(wParam);
            HWND control = reinterpret_cast<HWND>(lParam);
            SetBkMode(dc, TRANSPARENT);
            if (control == g_app.path)
            {
                SetTextColor(dc, PrimaryText);
                SetBkColor(dc, InputBackground);
                return reinterpret_cast<LRESULT>(g_app.inputBrush);
            }
            if (control == g_app.status)
                SetTextColor(dc, StatusGreen);
            else if (control == g_app.title || control == g_app.settingsTitle || control == g_app.pathLabel)
                SetTextColor(dc, PrimaryText);
            else
                SetTextColor(dc, SecondaryText);

            const bool inPanel = control == g_app.settingsTitle || control == g_app.intervalLabel
                || control == g_app.intervalSuffix || control == g_app.retentionLabel
                || control == g_app.retentionSuffix || control == g_app.pathLabel;
            return reinterpret_cast<LRESULT>(inPanel ? g_app.panelBrush : g_app.windowBrush);
        }
        case WM_CTLCOLOREDIT:
        {
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetTextColor(dc, PrimaryText);
            SetBkColor(dc, InputBackground);
            return reinterpret_cast<LRESULT>(g_app.inputBrush);
        }
        case WM_TIMER:
            if (wParam == CaptureTimer)
                RequestCapture();
            else if (wParam == SmokeTimer)
                FinishSmokeTest();
            return 0;
        case WM_COMMAND:
        {
            const int id = LOWORD(wParam);
            const int notification = HIWORD(wParam);
            if ((id == IdInterval || id == IdRetention) && notification == EN_KILLFOCUS)
            {
                SaveEditSetting(id);
                return 0;
            }
            if (notification != BN_CLICKED)
                break;

            if (id == IdCapture)
                RequestCapture();
            else if (id == IdPause)
            {
                g_app.paused = !g_app.paused;
                SetWindowTextW(g_app.pause, g_app.paused ? L"继续" : L"暂停");
                SetCaptureTimer();
                SetCapturingUi(false);
                if (!g_app.paused)
                    RequestCapture();
            }
            else if (id == IdOpen)
                OpenFolder(g_app.recordsRoot);
            else if (id == IdPreview)
                ShowPreview(false, g_app.lastSnapshot);
            else if (id == IdStartup)
            {
                const bool checked = Button_GetCheck(g_app.startup) != BST_CHECKED;
                Button_SetCheck(g_app.startup, checked ? BST_CHECKED : BST_UNCHECKED);
                InvalidateRect(g_app.startup, nullptr, TRUE);
                if (g_app.normalMode)
                    SetStartupEnabled(checked);
            }
            else if (id == IdBlockEndSession)
            {
                const bool checked = Button_GetCheck(g_app.blockEndSession) != BST_CHECKED;
                Button_SetCheck(g_app.blockEndSession, checked ? BST_CHECKED : BST_UNCHECKED);
                InvalidateRect(g_app.blockEndSession, nullptr, TRUE);
                g_app.settings.blockEndSession = checked;
                if (g_app.normalMode)
                    SaveBlockEndSession(g_app.settings.blockEndSession);
                ApplyShutdownProtection();
            }
            return 0;
        }
        case CaptureDoneMessage:
        {
            std::unique_ptr<CaptureResult> result(reinterpret_cast<CaptureResult*>(lParam));
            g_app.captureRunning = false;
            SetCapturingUi(false);
            UpdateRecentSummary(result.get());
            return 0;
        }
        case CaptureFailedMessage:
        {
            std::unique_ptr<std::wstring> error(reinterpret_cast<std::wstring*>(lParam));
            g_app.captureRunning = false;
            SetCapturingUi(false);
            SetWindowTextW(g_app.statusDetail, error->c_str());
            return 0;
        }
        case ShowRecoveryMessage:
        {
            const std::wstring requested = g_app.session.lastSnapshotPath.empty() ? g_app.lastSnapshot : g_app.session.lastSnapshotPath;
            ShowPreview(wParam != FALSE, requested);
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
            DestroyWindow(window);
            return 0;
        case WM_DESTROY:
            KillTimer(window, CaptureTimer);
            KillTimer(window, SmokeTimer);
            ShutdownBlockReasonDestroy(window);
            if (g_previewWindow != nullptr)
                DestroyWindow(g_previewWindow);
            if (g_app.normalMode && !g_app.cleanExitWritten)
            {
                MarkCleanExit();
                g_app.cleanExitWritten = true;
            }
            if (g_app.normalFont) DeleteObject(g_app.normalFont);
            if (g_app.titleFont) DeleteObject(g_app.titleFont);
            if (g_app.metricFont) DeleteObject(g_app.metricFont);
            if (g_app.windowBrush) DeleteObject(g_app.windowBrush);
            if (g_app.panelBrush) DeleteObject(g_app.panelBrush);
            if (g_app.inputBrush) DeleteObject(g_app.inputBrush);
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
        mainClass.hbrBackground = reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        mainClass.lpszClassName = MainClassName;
        mainClass.hIconSm = mainClass.hIcon;
        if (!RegisterClassExW(&mainClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            return false;

        WNDCLASSEXW previewClass = mainClass;
        previewClass.lpfnWndProc = PreviewWindowProc;
        previewClass.lpszClassName = PreviewClassName;
        previewClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        return RegisterClassExW(&previewClass) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand)
{
    SetProcessDPIAware();
    INITCOMMONCONTROLSEX controls{ sizeof(controls), ICC_STANDARD_CLASSES | ICC_UPDOWN_CLASS };
    InitCommonControlsEx(&controls);
    GdiplusStartupInput gdiplusInput;
    GdiplusStartup(&g_gdiplusToken, &gdiplusInput, nullptr);

    const auto arguments = CommandLineArguments();
    const int captureWindowIndex = ArgumentIndex(arguments, L"--capture-window");
    if (captureWindowIndex >= 0 && captureWindowIndex + 2 < static_cast<int>(arguments.size()))
    {
        const auto raw = _wcstoui64(arguments[static_cast<size_t>(captureWindowIndex + 1)].c_str(), nullptr, 0);
        const int result = CaptureWindowImage(reinterpret_cast<HWND>(static_cast<ULONG_PTR>(raw)), arguments[static_cast<size_t>(captureWindowIndex + 2)]);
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
    const int smokeIndex = uiSmokeIndex >= 0 ? uiSmokeIndex : (previewSmokeIndex >= 0 ? previewSmokeIndex : shutdownSmokeIndex);

    g_app.normalMode = smokeIndex < 0;
    g_app.previewSmoke = previewSmokeIndex >= 0;
    g_app.shutdownSmoke = shutdownSmokeIndex >= 0;
    g_app.settings = LoadSettings();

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

    HWND window = CreateWindowExW(
        0,
        MainClassName,
        L"窗口足迹 Lite",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        860,
        430,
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
    ShowWindow(window, (startupLaunch && !g_app.session.previousRunWasUnclean) ? SW_MINIMIZE : showCommand);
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
