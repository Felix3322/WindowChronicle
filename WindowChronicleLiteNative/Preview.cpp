#include "WindowChronicleLite.h"
#include "Theme.h"
#include "Strings.h"
#include "UiShared.h"

#include <gdiplus.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#ifdef max
#undef max
#endif
#ifdef min
#undef min
#endif

using namespace Chronicle;
using namespace Gdiplus;

namespace Chronicle::Ui
{
    namespace
    {
        constexpr wchar_t PreviewClassName[] = L"WindowChronicleLitePreviewWindow";

        enum PreviewItem
        {
            PreviewNone = 0,
            PreviewOpenFolder,
            PreviewOpenImage,
            PreviewRecordList,
            PreviewWindowList,
            PreviewDetailPane
        };

        struct TabInfo
        {
            std::wstring displayName;
            std::wstring location;
            bool selected = false;
        };

        struct WindowInfo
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
            std::vector<TabInfo> explorerTabs;
        };

        struct RecordInfo
        {
            std::wstring capturedAt;
            std::wstring desktopScreenshot;
            std::vector<WindowInfo> windows;
        };

        struct DetailField
        {
            std::wstring label;
            std::wstring value;
            bool emphasis = false;
        };

        // 三个面板共用的极简滚动列表状态。
        struct ScrollPane
        {
            RECT bounds{};
            int itemHeight = 0;
            int count = 0;
            int contentHeight = 0;
            int selected = -1;
            int hot = -1;
            int scroll = 0;
            bool dragging = false;
            int dragOrigin = 0;
            int dragScrollOrigin = 0;
        };

        struct PreviewState
        {
            HWND window = nullptr;
            HWND owner = nullptr;
            Metrics metrics;

            std::wstring recordsRoot;
            std::vector<HistoryEntry> entries;
            RecordInfo record;
            std::wstring selectedDirectory;
            std::wstring currentImagePath;
            std::unique_ptr<Image> image;
            std::vector<DetailField> details;

            ScrollPane records;
            ScrollPane windows;
            ScrollPane detail;

            RECT toolbar{};
            RECT titleRect{};
            RECT summaryRect{};
            RECT warningRect{};
            RECT openFolderButton{};
            RECT openImageButton{};
            RECT recordsHeader{};
            RECT windowsHeader{};
            RECT imageArea{};
            RECT imageCaption{};
            RECT detailHeader{};

            std::wstring summary;
            std::wstring imageCaptionText;

            PreviewItem hot = PreviewNone;
            PreviewItem pressed = PreviewNone;
            PreviewItem activePane = PreviewWindowList;
            int selectedWindow = -1;
            bool recovery = false;
        };

        HWND g_previewWindow = nullptr;

        PreviewState* StateOf(HWND window)
        {
            return reinterpret_cast<PreviewState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        }

        int Sc(const PreviewState* state, int dip) { return state->metrics.Scale(dip); }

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

        // ------------------------------------------------------------------
        // snapshot.json 解析（不引入第三方库，只解析本程序自己写出的结构）
        // ------------------------------------------------------------------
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

        RecordInfo ParseRecord(const std::wstring& directory)
        {
            RecordInfo record;
            const std::wstring json = ReadUtf8File(Combine(directory, L"snapshot.json"));
            if (json.empty())
                return record;
            record.capturedAt = JsonStringField(json, L"CapturedAtLocal");
            record.desktopScreenshot = JsonStringField(json, L"FullDesktopScreenshot");
            const std::wstring windowsArray = JsonCompositeField(json, L"Windows", L'[', L']');
            for (const auto& object : JsonObjectItems(windowsArray))
            {
                WindowInfo item;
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
                    TabInfo tab;
                    tab.displayName = JsonStringField(tabObject, L"DisplayName");
                    tab.location = JsonStringField(tabObject, L"Location");
                    tab.selected = JsonBoolField(tabObject, L"IsSelected");
                    item.explorerTabs.push_back(std::move(tab));
                }
                record.windows.push_back(std::move(item));
            }
            return record;
        }

        // ------------------------------------------------------------------
        // 数据加载
        // ------------------------------------------------------------------
        std::wstring LastPart(const std::wstring& path)
        {
            const size_t position = path.find_last_of(L"\\/");
            return position == std::wstring::npos ? path : path.substr(position + 1);
        }

        std::wstring ImagePathOf(const PreviewState* state, const std::wstring& relative)
        {
            if (relative.empty())
                return L"";
            std::wstring normalized = relative;
            std::replace(normalized.begin(), normalized.end(), L'/', L'\\');
            return Combine(state->selectedDirectory, normalized);
        }

        // 刻意不叫 LoadImage：windows.h 把该名字宏替换成 LoadImageW。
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
        }

        void BuildDetails(PreviewState* state)
        {
            state->details.clear();
            if (state->selectedWindow < 0)
            {
                size_t screenshots = state->record.desktopScreenshot.empty() ? 0 : 1;
                size_t tabs = 0;
                for (const auto& item : state->record.windows)
                {
                    if (!item.screenshotFile.empty()) ++screenshots;
                    tabs += item.explorerTabs.size();
                }
                state->details.push_back({ S(Str::FieldCapturedAt),
                    state->record.capturedAt.empty() ? S(Str::ValueUnknown)
                        : FormatIsoTimestamp(state->record.capturedAt), true });
                state->details.push_back({ S(Str::FieldWindows),
                    std::to_wstring(state->record.windows.size()), false });
                state->details.push_back({ S(Str::FieldScreenshots), std::to_wstring(screenshots), false });
                state->details.push_back({ S(Str::FieldTabs), std::to_wstring(tabs), false });
                state->details.push_back({ S(Str::FieldDirectory), state->selectedDirectory, false });
                return;
            }

            const auto& item = state->record.windows[static_cast<size_t>(state->selectedWindow)];
            state->details.push_back({ S(Str::FieldTitle),
                item.title.empty() ? S(Str::ValueNoTitle) : item.title, true });
            state->details.push_back({ S(Str::FieldProcess),
                item.processName + L"    PID " + std::to_wstring(item.processId), false });
            state->details.push_back({ S(Str::FieldCommandLine),
                item.processCommandLine.empty() ? S(Str::ValueUnreadable) : item.processCommandLine, false });
            state->details.push_back({ S(Str::FieldWindowClass), item.windowClass, false });

            std::wstring geometry = std::to_wstring(item.bounds.width) + L" × " + std::to_wstring(item.bounds.height)
                + L"    " + S(Str::GeometryAt) + L" " + std::to_wstring(item.bounds.x)
                + L", " + std::to_wstring(item.bounds.y);
            if (item.minimized)
                geometry += std::wstring(L"    ") + S(Str::ValueMinimized);
            state->details.push_back({ S(Str::FieldGeometry), geometry, false });
            state->details.push_back({ S(Str::FieldScreenshotStatus),
                item.screenshotStatus.empty() ? S(Str::ValueUnknown) : item.screenshotStatus, false });

            if (!item.explorerTabs.empty())
            {
                std::wstring tabs;
                for (const auto& tab : item.explorerTabs)
                {
                    if (!tabs.empty())
                        tabs += L"\n";
                    tabs += (tab.selected ? L"● " : L"○ ");
                    tabs += tab.displayName.empty() ? S(Str::ValueUnnamed) : tab.displayName;
                    tabs += L"\n    ";
                    tabs += tab.location.empty() ? S(Str::ValuePathUnreadable) : tab.location;
                }
                state->details.push_back({ S(Str::FieldTabs), tabs, false });
            }
        }

        void SelectWindow(PreviewState* state, int listIndex)
        {
            state->windows.selected = listIndex;
            state->selectedWindow = listIndex - 1;
            state->detail.scroll = 0;

            if (state->selectedWindow < 0)
            {
                state->imageCaptionText = S(Str::ItemFullDesktop);
                LoadPreviewImage(state,ImagePathOf(state, state->record.desktopScreenshot));
            }
            else if (state->selectedWindow < static_cast<int>(state->record.windows.size()))
            {
                const auto& item = state->record.windows[static_cast<size_t>(state->selectedWindow)];
                // 窗口标题常是长路径，尾部截断会丢掉最有辨识度的部分，改中间截断。
                state->imageCaptionText = item.processName + L"  ·  " +
                    (item.title.empty() ? std::wstring(S(Str::ValueNoTitle))
                        : TruncateMiddle(CollapseWhitespace(item.title), 52));
                LoadPreviewImage(state,ImagePathOf(state, item.screenshotFile));
            }
            BuildDetails(state);
        }

        void SelectRecord(PreviewState* state, int index)
        {
            if (index < 0 || index >= static_cast<int>(state->entries.size()))
                return;
            state->records.selected = index;
            state->selectedDirectory = state->entries[static_cast<size_t>(index)].directoryPath;
            state->record = ParseRecord(state->selectedDirectory);
            if (state->record.desktopScreenshot.empty() &&
                FileExists(Combine(state->selectedDirectory, L"desktop-full.jpg")))
                state->record.desktopScreenshot = L"desktop-full.jpg";

            state->windows.count = static_cast<int>(state->record.windows.size()) + 1;
            state->windows.scroll = 0;

            size_t tabs = 0;
            for (const auto& item : state->record.windows)
                tabs += item.explorerTabs.size();
            const std::wstring stamp = state->record.capturedAt.empty()
                ? SnapshotDay(state->selectedDirectory) + L" " + FormatSnapshotTime(state->selectedDirectory, true)
                : FormatIsoTimestamp(state->record.capturedAt);
            state->summary = stamp + L"    ·    "
                + Format(Str::SummaryWindows, static_cast<int>(state->record.windows.size()))
                + L"    ·    " + Format(Str::SummaryTabs, static_cast<int>(tabs));
            SelectWindow(state, 0);
        }

        // ------------------------------------------------------------------
        // 滚动面板
        // ------------------------------------------------------------------
        int PaneViewport(const ScrollPane& pane) { return pane.bounds.bottom - pane.bounds.top; }

        void ClampPane(ScrollPane& pane)
        {
            const int maximum = (std::max)(0, pane.contentHeight - PaneViewport(pane));
            pane.scroll = (std::max)(0, (std::min)(maximum, pane.scroll));
        }

        bool PaneNeedsScrollbar(const ScrollPane& pane)
        {
            return pane.contentHeight > PaneViewport(pane);
        }

        RECT PaneThumb(const PreviewState* state, const ScrollPane& pane)
        {
            if (!PaneNeedsScrollbar(pane))
                return RECT{ 0, 0, 0, 0 };
            const int viewport = PaneViewport(pane);
            const int width = Sc(state, 4);
            const int right = pane.bounds.right - Sc(state, 3);
            const int height = (std::max)(Sc(state, 28), MulDiv(viewport, viewport, pane.contentHeight));
            const int travel = viewport - height;
            const int overflow = pane.contentHeight - viewport;
            const int top = pane.bounds.top + (overflow > 0 ? MulDiv(travel, pane.scroll, overflow) : 0);
            return RECT{ right - width, top, right, top + height };
        }

        int PaneItemAt(const ScrollPane& pane, POINT point)
        {
            if (!Contains(pane.bounds, point) || pane.itemHeight <= 0)
                return -1;
            const int index = (point.y - pane.bounds.top + pane.scroll) / pane.itemHeight;
            return index >= 0 && index < pane.count ? index : -1;
        }

        void EnsurePaneVisible(ScrollPane& pane, int index)
        {
            if (index < 0 || pane.itemHeight <= 0)
                return;
            const int top = index * pane.itemHeight;
            const int bottom = top + pane.itemHeight;
            if (top < pane.scroll)
                pane.scroll = top;
            else if (bottom > pane.scroll + PaneViewport(pane))
                pane.scroll = bottom - PaneViewport(pane);
            ClampPane(pane);
        }

        // ------------------------------------------------------------------
        // 布局
        // ------------------------------------------------------------------
        // 详情面板排成“标签列 + 取值列”，右栏变宽后不再是一长条竖排。
        constexpr int DetailLabelWidthDip = 96;
        constexpr int DetailGapDip = 16;

        int DetailValueWidth(const PreviewState* state)
        {
            const int inner = state->detail.bounds.right - state->detail.bounds.left
                - Sc(state, 16) * 2 - Sc(state, 8);
            return (std::max)(Sc(state, 120), inner - Sc(state, DetailLabelWidthDip) - Sc(state, DetailGapDip));
        }

        int MeasureFieldHeight(const PreviewState* state, HDC dc, const DetailField& field, int valueWidth)
        {
            RECT measure{ 0, 0, valueWidth, 0 };
            HGDIOBJ previous = SelectObject(dc,
                state->metrics.Font(field.emphasis ? TextStyle::BodyStrong : TextStyle::Body));
            DrawTextW(dc, field.value.c_str(), -1, &measure,
                DT_CALCRECT | DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX);
            SelectObject(dc, previous);
            return (std::max)(Sc(state, 20), static_cast<int>(measure.bottom));
        }

        int MeasureDetailHeight(PreviewState* state, HDC dc, int valueWidth)
        {
            int total = Sc(state, 12);
            for (const auto& field : state->details)
                total += MeasureFieldHeight(state, dc, field, valueWidth) + Sc(state, 12);
            return total;
        }

        void LayoutPreview(PreviewState* state)
        {
            RECT client{};
            GetClientRect(state->window, &client);
            const int width = client.right;
            const int height = client.bottom;
            const int pad = Sc(state, 20);
            const int gap = Sc(state, 12);
            HDC dc = GetDC(state->window);

            int y = pad;
            if (state->recovery)
            {
                state->warningRect = MakeRect(pad, y, width - pad * 2, Sc(state, 44));
                y += Sc(state, 44) + gap;
            }
            else
            {
                state->warningRect = RECT{ 0, 0, 0, 0 };
            }

            const int buttonHeight = Sc(state, 32);
            const int buttonWidth = Sc(state, 108);
            state->openImageButton = MakeRect(width - pad - buttonWidth, y, buttonWidth, buttonHeight);
            state->openFolderButton = MakeRect(state->openImageButton.left - Sc(state, 8) - buttonWidth, y,
                buttonWidth, buttonHeight);
            state->titleRect = RECT{ pad, y - Sc(state, 2), state->openFolderButton.left - gap, y + Sc(state, 24) };
            state->summaryRect = RECT{ pad, y + Sc(state, 24), state->openFolderButton.left - gap,
                y + Sc(state, 44) };
            y += Sc(state, 44) + Sc(state, 18);

            const int headerHeight = Sc(state, 22);
            const int bodyTop = y + headerHeight;
            const int bodyBottom = height - pad;
            const int recordsWidth = (std::min)(Sc(state, 250), (std::max)(Sc(state, 170), width / 5));
            const int windowsWidth = (std::min)(Sc(state, 300), (std::max)(Sc(state, 200), width / 4));

            state->recordsHeader = RECT{ pad, y, pad + recordsWidth, y + headerHeight };
            state->records.bounds = RECT{ pad, bodyTop, pad + recordsWidth, bodyBottom };
            state->records.itemHeight = Sc(state, 54);
            state->records.count = static_cast<int>(state->entries.size());
            state->records.contentHeight = state->records.count * state->records.itemHeight;

            const int windowsLeft = state->records.bounds.right + gap;
            state->windowsHeader = RECT{ windowsLeft, y, windowsLeft + windowsWidth, y + headerHeight };
            state->windows.bounds = RECT{ windowsLeft, bodyTop, windowsLeft + windowsWidth, bodyBottom };
            state->windows.itemHeight = Sc(state, 48);
            state->windows.contentHeight = state->windows.count * state->windows.itemHeight;

            // 右侧合并成一列：截图在上、元数据在下，高度按 2:1 分。
            const int rightLeft = state->windows.bounds.right + gap;
            const int rightRight = (std::max)(rightLeft + Sc(state, 240), width - pad);
            const int bodyHeight = bodyBottom - bodyTop;
            const int detailHeight = (std::max)(Sc(state, 150),
                (bodyHeight - headerHeight - gap) / 3);
            const int imageBottom = bodyBottom - detailHeight - headerHeight - gap;

            state->imageCaption = RECT{ rightLeft, y, rightRight, y + headerHeight };
            state->imageArea = RECT{ rightLeft, bodyTop, rightRight,
                (std::max)(bodyTop + Sc(state, 120), imageBottom) };
            state->detailHeader = RECT{ rightLeft, state->imageArea.bottom + gap, rightRight,
                state->imageArea.bottom + gap + headerHeight };
            state->detail.bounds = RECT{ rightLeft, state->detailHeader.bottom, rightRight, bodyBottom };
            state->detail.itemHeight = 0;
            state->detail.count = 0;
            state->detail.contentHeight = MeasureDetailHeight(state, dc, DetailValueWidth(state));

            ClampPane(state->records);
            ClampPane(state->windows);
            ClampPane(state->detail);
            ReleaseDC(state->window, dc);
        }

        // ------------------------------------------------------------------
        // 绘制
        // ------------------------------------------------------------------
        void DrawPaneShape(Graphics& graphics, const PreviewState* state, const ScrollPane& pane,
            const Palette& palette)
        {
            FillRoundedRectWithStroke(graphics, ToRectF(pane.bounds), static_cast<float>(Sc(state, 8)),
                palette.cardBackground, palette.cardStroke);
        }

        void DrawPaneScrollbar(Graphics& graphics, const PreviewState* state, const ScrollPane& pane,
            const Palette& palette, bool active)
        {
            if (!PaneNeedsScrollbar(pane))
                return;
            RECT thumb = PaneThumb(state, pane);
            if (!active)
                thumb.left = thumb.right - Sc(state, 2);
            FillRoundedRect(graphics, ToRectF(thumb), (thumb.right - thumb.left) / 2.0f,
                active ? palette.textSecondary : palette.textTertiary);
        }

        void DrawButtonShape(Graphics& graphics, const PreviewState* state, const RECT& bounds, PreviewItem id,
            const Palette& palette, bool enabled)
        {
            const bool hot = state->hot == id && enabled;
            const bool pressed = state->pressed == id && hot;
            const COLORREF fill = !enabled ? palette.controlBackgroundPressed
                : (pressed ? palette.controlBackgroundPressed
                    : (hot ? palette.controlBackgroundHover : palette.controlBackground));
            FillRoundedRectWithStroke(graphics, ToRectF(bounds), static_cast<float>(Sc(state, 6)),
                fill, palette.controlStroke);
        }

        void PaintPreviewShapes(Graphics& graphics, PreviewState* state, const Palette& palette)
        {
            if (state->recovery)
            {
                // Fluent 的警示条：淡色底 + 左侧色条。
                FillRoundedRectWithStroke(graphics, ToRectF(state->warningRect),
                    static_cast<float>(Sc(state, 6)),
                    Blend(palette.caution, palette.windowBackground, palette.dark ? 0.14 : 0.18),
                    Blend(palette.caution, palette.windowBackground, 0.40));
                RECT bar = state->warningRect;
                bar.right = bar.left + Sc(state, 3);
                FillRoundedRect(graphics, ToRectF(bar), Sc(state, 3) / 2.0f, palette.caution);
                RECT icon = MakeRect(state->warningRect.left + Sc(state, 16),
                    state->warningRect.top + (state->warningRect.bottom - state->warningRect.top - Sc(state, 16)) / 2,
                    Sc(state, 16), Sc(state, 16));
                DrawGlyph(graphics, Glyph::Warning, ToRectF(icon), palette.caution,
                    static_cast<float>(state->metrics.Dpi()) / 96.0f * 1.4f);
            }

            DrawButtonShape(graphics, state, state->openFolderButton, PreviewOpenFolder, palette, true);
            DrawButtonShape(graphics, state, state->openImageButton, PreviewOpenImage, palette,
                !state->currentImagePath.empty());

            DrawPaneShape(graphics, state, state->records, palette);
            DrawPaneShape(graphics, state, state->windows, palette);
            DrawPaneShape(graphics, state, state->detail, palette);

            // 记录列表项
            graphics.SetClip(ToRectF(state->records.bounds));
            for (int index = 0; index < state->records.count; ++index)
            {
                const int top = state->records.bounds.top + index * state->records.itemHeight - state->records.scroll;
                if (top + state->records.itemHeight < state->records.bounds.top || top > state->records.bounds.bottom)
                    continue;
                const RECT item{ state->records.bounds.left + Sc(state, 4), top + Sc(state, 2),
                    state->records.bounds.right - Sc(state, 6), top + state->records.itemHeight - Sc(state, 2) };
                const bool selected = index == state->records.selected;
                const bool hot = index == state->records.hot;
                if (selected || hot)
                {
                    FillRoundedRect(graphics, ToRectF(item), static_cast<float>(Sc(state, 5)),
                        selected ? Blend(palette.accent, palette.cardBackground, palette.dark ? 0.28 : 0.18)
                            : palette.subtleHover);
                }
                if (selected)
                {
                    // 选中项左侧的强调条，与 Windows 11 列表一致。
                    const RECT marker{ item.left + Sc(state, 2),
                        item.top + (item.bottom - item.top) / 2 - Sc(state, 9),
                        item.left + Sc(state, 5),
                        item.top + (item.bottom - item.top) / 2 + Sc(state, 9) };
                    FillRoundedRect(graphics, ToRectF(marker), Sc(state, 3) / 2.0f, palette.accent);
                }
            }
            graphics.ResetClip();
            DrawPaneScrollbar(graphics, state, state->records, palette,
                state->activePane == PreviewRecordList || state->records.dragging);

            // 窗口列表项
            graphics.SetClip(ToRectF(state->windows.bounds));
            for (int index = 0; index < state->windows.count; ++index)
            {
                const int top = state->windows.bounds.top + index * state->windows.itemHeight - state->windows.scroll;
                if (top + state->windows.itemHeight < state->windows.bounds.top || top > state->windows.bounds.bottom)
                    continue;
                const RECT item{ state->windows.bounds.left + Sc(state, 4), top + Sc(state, 2),
                    state->windows.bounds.right - Sc(state, 6), top + state->windows.itemHeight - Sc(state, 2) };
                const bool selected = index == state->windows.selected;
                const bool hot = index == state->windows.hot;
                if (selected || hot)
                {
                    FillRoundedRect(graphics, ToRectF(item), static_cast<float>(Sc(state, 5)),
                        selected ? Blend(palette.accent, palette.cardBackground, palette.dark ? 0.28 : 0.18)
                            : palette.subtleHover);
                }
                if (selected)
                {
                    const RECT marker{ item.left + Sc(state, 2),
                        item.top + (item.bottom - item.top) / 2 - Sc(state, 8),
                        item.left + Sc(state, 5),
                        item.top + (item.bottom - item.top) / 2 + Sc(state, 8) };
                    FillRoundedRect(graphics, ToRectF(marker), Sc(state, 3) / 2.0f, palette.accent);
                }

                const RECT icon = MakeRect(item.left + Sc(state, 14),
                    item.top + (item.bottom - item.top - Sc(state, 16)) / 2, Sc(state, 16), Sc(state, 16));
                Glyph glyph = Glyph::Windows;
                if (index == 0)
                    glyph = Glyph::Image;
                else if (index - 1 < static_cast<int>(state->record.windows.size()) &&
                    !state->record.windows[static_cast<size_t>(index - 1)].explorerTabs.empty())
                    glyph = Glyph::Tab;
                DrawGlyph(graphics, glyph, ToRectF(icon),
                    selected ? palette.accent : palette.textTertiary,
                    static_cast<float>(state->metrics.Dpi()) / 96.0f * 1.3f);
            }
            graphics.ResetClip();
            DrawPaneScrollbar(graphics, state, state->windows, palette,
                state->activePane == PreviewWindowList || state->windows.dragging);

            // 截图区
            FillRoundedRectWithStroke(graphics, ToRectF(state->imageArea), static_cast<float>(Sc(state, 8)),
                palette.imageMat, palette.cardStroke);
            if (state->image)
            {
                const UINT sourceWidth = state->image->GetWidth();
                const UINT sourceHeight = state->image->GetHeight();
                const int inset = Sc(state, 10);
                const int availableWidth = (std::max)(1, static_cast<int>(state->imageArea.right
                    - state->imageArea.left) - inset * 2);
                const int availableHeight = (std::max)(1, static_cast<int>(state->imageArea.bottom
                    - state->imageArea.top) - inset * 2);
                const double scale = (std::min)(
                    static_cast<double>(availableWidth) / (std::max<UINT>)(1, sourceWidth),
                    static_cast<double>(availableHeight) / (std::max<UINT>)(1, sourceHeight));
                const int drawWidth = (std::max)(1, static_cast<int>(sourceWidth * scale));
                const int drawHeight = (std::max)(1, static_cast<int>(sourceHeight * scale));
                const int x = state->imageArea.left + inset + (availableWidth - drawWidth) / 2;
                const int y = state->imageArea.top + inset + (availableHeight - drawHeight) / 2;

                const RectF target(static_cast<float>(x), static_cast<float>(y),
                    static_cast<float>(drawWidth), static_cast<float>(drawHeight));
                graphics.SetInterpolationMode(InterpolationModeHighQualityBicubic);
                graphics.DrawImage(state->image.get(), target);
                graphics.SetInterpolationMode(InterpolationModeDefault);
                StrokeRoundedRect(graphics, target, 0.0f, palette.cardStroke, 1.0f);
            }

            DrawPaneScrollbar(graphics, state, state->detail, palette,
                state->activePane == PreviewDetailPane || state->detail.dragging);
        }

        void PaintPreviewTexts(HDC dc, PreviewState* state, const Palette& palette)
        {
            if (state->recovery)
            {
                RECT text = state->warningRect;
                text.left += Sc(state, 42);
                text.right -= Sc(state, 16);
                DrawLabel(dc, S(Str::RecoveryNotice),
                    state->metrics.Font(TextStyle::Body), text, palette.textPrimary,
                    TextLeft | TextMiddle | TextEllipsis);
            }

            DrawLabel(dc, S(state->recovery ? Str::RecoveryTitle : Str::PreviewTitle),
                state->metrics.Font(TextStyle::Subtitle), state->titleRect, palette.textPrimary,
                TextLeft | TextBottom | TextEllipsis);
            DrawLabel(dc, state->summary, state->metrics.Font(TextStyle::Caption), state->summaryRect,
                palette.textSecondary, TextLeft | TextMiddle | TextEllipsis);

            DrawLabel(dc, S(Str::ButtonOpenFolder), state->metrics.Font(TextStyle::Body),
                state->openFolderButton, palette.textPrimary, TextCenter | TextMiddle);
            DrawLabel(dc, S(Str::ButtonViewOriginal), state->metrics.Font(TextStyle::Body),
                state->openImageButton,
                state->currentImagePath.empty() ? palette.textDisabled : palette.textPrimary,
                TextCenter | TextMiddle);

            DrawLabel(dc, S(Str::PaneRecords), state->metrics.Font(TextStyle::BodyStrong), state->recordsHeader,
                palette.textPrimary, TextLeft | TextMiddle);
            DrawLabel(dc, S(Str::PaneWindows), state->metrics.Font(TextStyle::BodyStrong), state->windowsHeader,
                palette.textPrimary, TextLeft | TextMiddle);
            DrawLabel(dc, S(Str::PaneDetails), state->metrics.Font(TextStyle::BodyStrong), state->detailHeader,
                palette.textPrimary, TextLeft | TextMiddle);
            DrawLabel(dc, state->imageCaptionText, state->metrics.Font(TextStyle::BodyStrong),
                state->imageCaption, palette.textPrimary, TextLeft | TextMiddle | TextEllipsis);

            // 记录列表
            HRGN recordsClip = CreateRectRgn(state->records.bounds.left, state->records.bounds.top,
                state->records.bounds.right, state->records.bounds.bottom);
            SelectClipRgn(dc, recordsClip);
            for (int index = 0; index < state->records.count; ++index)
            {
                const int top = state->records.bounds.top + index * state->records.itemHeight - state->records.scroll;
                if (top + state->records.itemHeight < state->records.bounds.top || top > state->records.bounds.bottom)
                    continue;
                const bool selected = index == state->records.selected;
                const int left = state->records.bounds.left + Sc(state, 16);
                const int right = state->records.bounds.right - Sc(state, 12);
                const RECT timeRect{ left, top + Sc(state, 9), right, top + Sc(state, 29) };
                const RECT dayRect{ left, top + Sc(state, 28), right, top + Sc(state, 46) };
                const std::wstring& directory = state->entries[static_cast<size_t>(index)].directoryPath;
                DrawLabel(dc, FormatSnapshotTime(directory, true),
                    state->metrics.Font(selected ? TextStyle::BodyStrong : TextStyle::Body), timeRect,
                    palette.textPrimary, TextLeft | TextMiddle | TextEllipsis);
                DrawLabel(dc, SnapshotDay(directory),
                    state->metrics.Font(TextStyle::Caption), dayRect, palette.textTertiary,
                    TextLeft | TextMiddle | TextEllipsis);
            }
            SelectClipRgn(dc, nullptr);
            DeleteObject(recordsClip);

            // 窗口列表
            HRGN windowsClip = CreateRectRgn(state->windows.bounds.left, state->windows.bounds.top,
                state->windows.bounds.right, state->windows.bounds.bottom);
            SelectClipRgn(dc, windowsClip);
            for (int index = 0; index < state->windows.count; ++index)
            {
                const int top = state->windows.bounds.top + index * state->windows.itemHeight - state->windows.scroll;
                if (top + state->windows.itemHeight < state->windows.bounds.top || top > state->windows.bounds.bottom)
                    continue;
                const bool selected = index == state->windows.selected;
                const int left = state->windows.bounds.left + Sc(state, 40);
                const int right = state->windows.bounds.right - Sc(state, 12);
                std::wstring primary;
                std::wstring secondary;
                if (index == 0)
                {
                    primary = S(Str::ItemFullDesktop);
                    secondary = S(Str::ItemFullDesktopHint);
                }
                else
                {
                    const auto& item = state->record.windows[static_cast<size_t>(index - 1)];
                    primary = item.processName.empty() ? S(Str::ValueUnknownProcess) : item.processName;
                    secondary = CollapseWhitespace(item.title);
                    if (secondary.empty())
                        secondary = S(Str::ValueNoTitle);
                }
                const RECT primaryRect{ left, top + Sc(state, 7), right, top + Sc(state, 26) };
                const RECT secondaryRect{ left, top + Sc(state, 25), right, top + Sc(state, 42) };
                DrawLabel(dc, primary, state->metrics.Font(selected ? TextStyle::BodyStrong : TextStyle::Body),
                    primaryRect, palette.textPrimary, TextLeft | TextMiddle | TextEllipsis);
                DrawLabel(dc, secondary, state->metrics.Font(TextStyle::Caption), secondaryRect,
                    palette.textTertiary, TextLeft | TextMiddle | TextEllipsis);
            }
            SelectClipRgn(dc, nullptr);
            DeleteObject(windowsClip);

            // 详情
            HRGN detailClip = CreateRectRgn(state->detail.bounds.left, state->detail.bounds.top,
                state->detail.bounds.right, state->detail.bounds.bottom);
            SelectClipRgn(dc, detailClip);
            const int detailLeft = state->detail.bounds.left + Sc(state, 16);
            const int labelWidth = Sc(state, DetailLabelWidthDip);
            const int valueLeft = detailLeft + labelWidth + Sc(state, DetailGapDip);
            const int valueWidth = DetailValueWidth(state);
            int detailY = state->detail.bounds.top + Sc(state, 12) - state->detail.scroll;
            for (const auto& field : state->details)
            {
                const int valueHeight = MeasureFieldHeight(state, dc, field, valueWidth);
                const RECT labelRect{ detailLeft, detailY, detailLeft + labelWidth,
                    detailY + Sc(state, 20) };
                DrawLabel(dc, field.label, state->metrics.Font(TextStyle::Caption), labelRect,
                    palette.textTertiary, TextLeft | TextMiddle | TextEllipsis);

                HFONT font = state->metrics.Font(field.emphasis ? TextStyle::BodyStrong : TextStyle::Body);
                const RECT valueRect{ valueLeft, detailY, valueLeft + valueWidth, detailY + valueHeight };
                DrawLabel(dc, field.value, font, valueRect, palette.textPrimary, TextLeft | TextTop | TextWrap);
                detailY += valueHeight + Sc(state, 12);
            }
            SelectClipRgn(dc, nullptr);
            DeleteObject(detailClip);

            if (!state->image)
            {
                DrawLabel(dc, S(Str::NoScreenshot), state->metrics.Font(TextStyle::Body), state->imageArea,
                    palette.textTertiary, TextCenter | TextMiddle);
            }
        }

        void PaintPreview(HWND window, PreviewState* state)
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
                    PaintPreviewShapes(graphics, state, palette);
                }
                PaintPreviewTexts(buffer.Dc(), state, palette);
            }
            EndPaint(window, &paint);
        }

        // ------------------------------------------------------------------
        // 交互
        // ------------------------------------------------------------------
        PreviewItem HitTestPreview(PreviewState* state, POINT point)
        {
            if (Contains(state->openFolderButton, point)) return PreviewOpenFolder;
            if (Contains(state->openImageButton, point)) return PreviewOpenImage;
            if (Contains(state->records.bounds, point)) return PreviewRecordList;
            if (Contains(state->windows.bounds, point)) return PreviewWindowList;
            if (Contains(state->detail.bounds, point)) return PreviewDetailPane;
            return PreviewNone;
        }

        ScrollPane* PaneOf(PreviewState* state, PreviewItem item)
        {
            switch (item)
            {
            case PreviewRecordList: return &state->records;
            case PreviewWindowList: return &state->windows;
            case PreviewDetailPane: return &state->detail;
            default: return nullptr;
            }
        }

        void MoveSelection(PreviewState* state, int delta)
        {
            if (state->activePane == PreviewRecordList && state->records.count > 0)
            {
                const int next = (std::max)(0, (std::min)(state->records.count - 1,
                    state->records.selected + delta));
                if (next != state->records.selected)
                {
                    SelectRecord(state, next);
                    EnsurePaneVisible(state->records, next);
                    LayoutPreview(state);
                }
            }
            else if (state->activePane == PreviewWindowList && state->windows.count > 0)
            {
                const int next = (std::max)(0, (std::min)(state->windows.count - 1,
                    state->windows.selected + delta));
                if (next != state->windows.selected)
                {
                    SelectWindow(state, next);
                    EnsurePaneVisible(state->windows, next);
                    LayoutPreview(state);
                }
            }
            InvalidateRect(state->window, nullptr, FALSE);
        }

        LRESULT CALLBACK PreviewWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
        {
            auto* state = StateOf(window);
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
                state->metrics.Reset(DpiForWindowCompat(window));
                const Palette& palette = CurrentPalette();
                ApplyImmersiveDarkMode(window, palette.dark);
                ApplyRoundedCorners(window);

                int selection = 0;
                if (!state->selectedDirectory.empty())
                {
                    for (size_t index = 0; index < state->entries.size(); ++index)
                    {
                        if (_wcsicmp(state->selectedDirectory.c_str(),
                            state->entries[index].directoryPath.c_str()) == 0)
                        {
                            selection = static_cast<int>(index);
                            break;
                        }
                    }
                }
                LayoutPreview(state);
                SelectRecord(state, selection);
                EnsurePaneVisible(state->records, selection);
                LayoutPreview(state);
                return 0;
            }

            case WM_GETMINMAXINFO:
            {
                auto* limits = reinterpret_cast<MINMAXINFO*>(lParam);
                const int dpi = state != nullptr ? static_cast<int>(state->metrics.Dpi()) : 96;
                limits->ptMinTrackSize.x = MulDiv(1000, dpi, 96);
                limits->ptMinTrackSize.y = MulDiv(600, dpi, 96);
                return 0;
            }

            case WM_DPICHANGED:
            {
                state->metrics.Reset(HIWORD(wParam));
                const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
                SetWindowPos(window, nullptr, suggested->left, suggested->top,
                    suggested->right - suggested->left, suggested->bottom - suggested->top,
                    SWP_NOZORDER | SWP_NOACTIVATE);
                LayoutPreview(state);
                InvalidateRect(window, nullptr, TRUE);
                return 0;
            }

            case WM_SIZE:
                LayoutPreview(state);
                InvalidateRect(window, nullptr, FALSE);
                return 0;

            case WM_ERASEBKGND:
                return 1;

            case WM_PAINT:
                PaintPreview(window, state);
                return 0;

            case WM_MOUSEMOVE:
            {
                POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
                bool changed = false;

                for (ScrollPane* pane : { &state->records, &state->windows, &state->detail })
                {
                    if (!pane->dragging)
                        continue;
                    const int viewport = PaneViewport(*pane);
                    const RECT thumb = PaneThumb(state, *pane);
                    const int travel = (std::max)(1, viewport - static_cast<int>(thumb.bottom - thumb.top));
                    const int overflow = (std::max)(0, pane->contentHeight - viewport);
                    pane->scroll = pane->dragScrollOrigin +
                        MulDiv(point.y - pane->dragOrigin, overflow, travel);
                    ClampPane(*pane);
                    InvalidateRect(window, nullptr, FALSE);
                    return 0;
                }

                const PreviewItem hit = HitTestPreview(state, point);
                if (hit != state->hot)
                {
                    state->hot = hit;
                    changed = true;
                    TrackMouseLeave(window);
                }
                const int recordHot = PaneItemAt(state->records, point);
                if (recordHot != state->records.hot) { state->records.hot = recordHot; changed = true; }
                const int windowHot = PaneItemAt(state->windows, point);
                if (windowHot != state->windows.hot) { state->windows.hot = windowHot; changed = true; }
                if (changed)
                    InvalidateRect(window, nullptr, FALSE);
                return 0;
            }

            case WM_MOUSELEAVE:
                state->hot = PreviewNone;
                state->records.hot = -1;
                state->windows.hot = -1;
                InvalidateRect(window, nullptr, FALSE);
                return 0;

            case WM_SETCURSOR:
                if (LOWORD(lParam) == HTCLIENT &&
                    (state->hot == PreviewOpenFolder || state->hot == PreviewOpenImage ||
                        state->records.hot >= 0 || state->windows.hot >= 0))
                {
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                    return TRUE;
                }
                break;

            case WM_LBUTTONDOWN:
            {
                POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
                for (ScrollPane* pane : { &state->records, &state->windows, &state->detail })
                {
                    if (!PaneNeedsScrollbar(*pane))
                        continue;
                    if (Contains(PaneThumb(state, *pane), point))
                    {
                        pane->dragging = true;
                        pane->dragOrigin = point.y;
                        pane->dragScrollOrigin = pane->scroll;
                        SetCapture(window);
                        return 0;
                    }
                }

                const PreviewItem hit = HitTestPreview(state, point);
                state->pressed = hit;
                if (hit == PreviewRecordList || hit == PreviewWindowList || hit == PreviewDetailPane)
                    state->activePane = hit;

                const int recordIndex = PaneItemAt(state->records, point);
                if (recordIndex >= 0 && recordIndex != state->records.selected)
                {
                    SelectRecord(state, recordIndex);
                    LayoutPreview(state);
                }
                const int windowIndex = PaneItemAt(state->windows, point);
                if (windowIndex >= 0 && windowIndex != state->windows.selected)
                {
                    SelectWindow(state, windowIndex);
                    LayoutPreview(state);
                }
                if (hit == PreviewOpenFolder || hit == PreviewOpenImage)
                    SetCapture(window);
                InvalidateRect(window, nullptr, FALSE);
                return 0;
            }

            case WM_LBUTTONUP:
            {
                POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
                bool wasDragging = false;
                for (ScrollPane* pane : { &state->records, &state->windows, &state->detail })
                {
                    if (pane->dragging)
                    {
                        pane->dragging = false;
                        wasDragging = true;
                    }
                }
                if (wasDragging)
                {
                    ReleaseCapture();
                    InvalidateRect(window, nullptr, FALSE);
                    return 0;
                }

                const PreviewItem pressed = state->pressed;
                state->pressed = PreviewNone;
                if (pressed == PreviewOpenFolder || pressed == PreviewOpenImage)
                {
                    ReleaseCapture();
                    if (HitTestPreview(state, point) == pressed)
                    {
                        if (pressed == PreviewOpenFolder && !state->selectedDirectory.empty())
                            OpenFolder(state->selectedDirectory);
                        else if (pressed == PreviewOpenImage && !state->currentImagePath.empty())
                            ShellExecuteW(nullptr, L"open", state->currentImagePath.c_str(), nullptr,
                                state->selectedDirectory.c_str(), SW_SHOWNORMAL);
                    }
                    InvalidateRect(window, nullptr, FALSE);
                }
                return 0;
            }

            case WM_MOUSEWHEEL:
            {
                POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
                ScreenToClient(window, &point);
                ScrollPane* pane = PaneOf(state, HitTestPreview(state, point));
                if (pane == nullptr)
                    pane = PaneOf(state, state->activePane);
                if (pane != nullptr)
                {
                    pane->scroll -= GET_WHEEL_DELTA_WPARAM(wParam) * Sc(state, 60) / WHEEL_DELTA;
                    ClampPane(*pane);
                    InvalidateRect(window, nullptr, FALSE);
                }
                return 0;
            }

            case WM_KEYDOWN:
                if (wParam == VK_ESCAPE) { DestroyWindow(window); return 0; }
                if (wParam == VK_DOWN) { MoveSelection(state, 1); return 0; }
                if (wParam == VK_UP) { MoveSelection(state, -1); return 0; }
                if (wParam == VK_NEXT) { MoveSelection(state, 8); return 0; }
                if (wParam == VK_PRIOR) { MoveSelection(state, -8); return 0; }
                if (wParam == VK_TAB)
                {
                    state->activePane = state->activePane == PreviewRecordList
                        ? PreviewWindowList : PreviewRecordList;
                    InvalidateRect(window, nullptr, FALSE);
                    return 0;
                }
                break;

            case WM_CLOSE:
                DestroyWindow(window);
                return 0;

            case WM_NCDESTROY:
                if (g_previewWindow == window)
                    g_previewWindow = nullptr;
                SetWindowLongPtrW(window, GWLP_USERDATA, 0);
                delete state;
                return 0;
            }
            return DefWindowProcW(window, message, wParam, lParam);
        }
    }

    std::wstring FormatSnapshotTime(const std::wstring& snapshotDirectory, bool withSeconds)
    {
        // 目录名由 Core.cpp 的 TimestampName() 生成：yyyyMMdd-HHmmss-fff。
        const std::wstring name = LastPart(snapshotDirectory);
        if (name.size() >= 15 && name[8] == L'-')
        {
            std::wstring text = name.substr(9, 2) + L":" + name.substr(11, 2);
            if (withSeconds)
                text += L":" + name.substr(13, 2);
            return text;
        }
        return name.empty() ? L"—" : name;
    }

    std::wstring SnapshotDay(const std::wstring& snapshotDirectory)
    {
        const size_t last = snapshotDirectory.find_last_of(L"\\/");
        if (last == std::wstring::npos || last == 0)
            return L"";
        const size_t previous = snapshotDirectory.find_last_of(L"\\/", last - 1);
        return previous == std::wstring::npos
            ? snapshotDirectory.substr(0, last)
            : snapshotDirectory.substr(previous + 1, last - previous - 1);
    }

    std::wstring FormatIsoTimestamp(const std::wstring& iso)
    {
        if (iso.size() < 19)
            return iso;
        std::wstring text = iso.substr(0, 19);
        const size_t separator = text.find(L'T');
        if (separator != std::wstring::npos)
            text[separator] = L' ';
        return text;
    }

    SnapshotCounts ReadSnapshotCounts(const std::wstring& snapshotDirectory)
    {
        SnapshotCounts counts;
        if (snapshotDirectory.empty())
            return counts;
        const RecordInfo record = ParseRecord(snapshotDirectory);
        if (record.windows.empty() && record.capturedAt.empty())
            return counts;

        counts.valid = true;
        counts.windows = static_cast<int>(record.windows.size());
        counts.screenshots = record.desktopScreenshot.empty() ? 0 : 1;
        if (counts.screenshots == 0 && FileExists(Combine(snapshotDirectory, L"desktop-full.jpg")))
            counts.screenshots = 1;
        for (const auto& item : record.windows)
        {
            if (!item.screenshotFile.empty())
                ++counts.screenshots;
            counts.explorerTabs += static_cast<int>(item.explorerTabs.size());
        }
        return counts;
    }

    bool RegisterPreviewClass(HINSTANCE instance)
    {
        WNDCLASSEXW previewClass{ sizeof(previewClass) };
        previewClass.style = CS_HREDRAW | CS_VREDRAW;
        previewClass.lpfnWndProc = PreviewWindowProc;
        previewClass.hInstance = instance;
        previewClass.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        previewClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        previewClass.hbrBackground = nullptr;
        previewClass.lpszClassName = PreviewClassName;
        previewClass.hIconSm = previewClass.hIcon;
        return RegisterClassExW(&previewClass) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }

    void ShowPreviewWindow(HWND owner, const std::wstring& recordsRoot, bool recovery,
        const std::wstring& requestedDirectory)
    {
        if (g_previewWindow != nullptr)
        {
            ShowWindow(g_previewWindow, SW_RESTORE);
            SetForegroundWindow(g_previewWindow);
            return;
        }

        auto entries = ListHistory(recordsRoot, 200);
        if (!requestedDirectory.empty() && DirectoryExists(requestedDirectory))
        {
            const auto found = std::find_if(entries.begin(), entries.end(), [&](const HistoryEntry& entry)
            {
                return _wcsicmp(entry.directoryPath.c_str(), requestedDirectory.c_str()) == 0;
            });
            if (found == entries.end())
                entries.insert(entries.begin(), HistoryEntry{ requestedDirectory, LastPart(requestedDirectory) });
        }
        if (entries.empty())
        {
            MessageBoxW(owner, S(Str::NoRecords), S(Str::AppName), MB_OK | MB_ICONINFORMATION);
            return;
        }

        auto state = std::make_unique<PreviewState>();
        state->owner = owner;
        state->recordsRoot = recordsRoot;
        state->entries = std::move(entries);
        state->selectedDirectory = requestedDirectory;
        state->recovery = recovery;

        const UINT dpi = DpiForWindowCompat(owner);
        g_previewWindow = CreateWindowExW(WS_EX_APPWINDOW, PreviewClassName,
            S(recovery ? Str::RecoveryTitle : Str::PreviewTitle),
            WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
            CW_USEDEFAULT, CW_USEDEFAULT,
            MulDiv(1240, static_cast<int>(dpi), 96), MulDiv(780, static_cast<int>(dpi), 96),
            owner, nullptr, GetModuleHandleW(nullptr), state.get());
        if (g_previewWindow != nullptr)
        {
            state.release();
            ShowWindow(g_previewWindow, SW_SHOW);
            SetForegroundWindow(g_previewWindow);
        }
    }

    HWND PreviewWindowHandle()
    {
        return g_previewWindow;
    }

    void ClosePreviewWindow()
    {
        if (g_previewWindow != nullptr)
            DestroyWindow(g_previewWindow);
    }

    void RefreshPreviewTheme()
    {
        if (g_previewWindow == nullptr)
            return;
        ApplyImmersiveDarkMode(g_previewWindow, CurrentPalette().dark);
        // 语言可能刚刚变过，标题与已生成的详情文案都要跟着刷新。
        auto* state = StateOf(g_previewWindow);
        if (state != nullptr)
        {
            SetWindowTextW(g_previewWindow, S(state->recovery ? Str::RecoveryTitle : Str::PreviewTitle));
            if (state->records.selected >= 0)
                SelectRecord(state, state->records.selected);
            LayoutPreview(state);
        }
        InvalidateRect(g_previewWindow, nullptr, TRUE);
    }

    bool SelectPreviewSmokeItem()
    {
        if (g_previewWindow == nullptr)
            return false;
        auto* state = StateOf(g_previewWindow);
        if (state == nullptr || state->record.windows.empty())
            return false;

        int selection = 1;
        for (size_t index = 0; index < state->record.windows.size(); ++index)
        {
            if (!state->record.windows[index].explorerTabs.empty())
            {
                selection = static_cast<int>(index) + 1;
                break;
            }
        }
        SelectWindow(state, selection);
        EnsurePaneVisible(state->windows, selection);
        LayoutPreview(state);
        InvalidateRect(g_previewWindow, nullptr, FALSE);
        return true;
    }

    std::string PreviewSmokeSummary()
    {
        if (g_previewWindow == nullptr)
            return "record-count=0\r\n";
        auto* state = StateOf(g_previewWindow);
        if (state == nullptr)
            return "record-count=0\r\n";
        std::ostringstream layout;
        layout << "record-count=" << state->entries.size()
            << "\r\nwindow-items=" << state->windows.count
            << "\r\nselected-window=" << state->selectedWindow
            << "\r\nselected-image=" << (!state->currentImagePath.empty())
            << "\r\ndetail-fields=" << state->details.size()
            << "\r\nraw-windows-text=false\r\n";
        return layout.str();
    }
}
