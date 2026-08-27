#include "WindowChronicleLite.h"

#include <shlobj.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <tlhelp32.h>
#include <gdiplus.h>
#include <wbemidl.h>
#include <uiautomation.h>
#include <algorithm>
#include <sstream>
#include <iomanip>
#include <mutex>
#include <ctime>

using namespace Gdiplus;

namespace Chronicle
{
    namespace
    {
        constexpr ULONGLONG MinimumFreeBytes = 512ULL * 1024ULL * 1024ULL;
        constexpr int ExitPrintWindow = 0;
        constexpr int ExitScreenFallback = 10;
        constexpr int ExitInvalidWindow = 20;
        constexpr int ExitCaptureFailed = 21;
        constexpr int ExitException = 30;
        constexpr int ExitTimeout = 40;
        std::mutex logMutex;
        std::mutex stateMutex;
        bool sessionStarted = false;
        bool sessionCleaned = false;
        ULONG_PTR gdiplusToken = 0;
        std::once_flag gdiplusOnce;

        void EnsureGdiPlus()
        {
            std::call_once(gdiplusOnce, []
            {
                GdiplusStartupInput input;
                GdiplusStartup(&gdiplusToken, &input, nullptr);
            });
        }

        std::wstring ParentPath(const std::wstring& path)
        {
            const size_t index = path.find_last_of(L"\\/");
            return index == std::wstring::npos ? L"" : path.substr(0, index);
        }

        std::wstring FileName(const std::wstring& path)
        {
            const size_t index = path.find_last_of(L"\\/");
            return index == std::wstring::npos ? path : path.substr(index + 1);
        }

        std::wstring WithoutExtension(const std::wstring& name)
        {
            const size_t index = name.find_last_of(L'.');
            return index == std::wstring::npos ? name : name.substr(0, index);
        }

        std::wstring Trim(const std::wstring& value)
        {
            const size_t first = value.find_first_not_of(L" \t\r\n");
            if (first == std::wstring::npos) return L"";
            return value.substr(first, value.find_last_not_of(L" \t\r\n") - first + 1);
        }

        std::string JsonEscape(const std::wstring& value)
        {
            const std::string utf8 = ToUtf8(value);
            std::ostringstream output;
            for (unsigned char ch : utf8)
            {
                switch (ch)
                {
                case '\\': output << "\\\\"; break;
                case '"': output << "\\\""; break;
                case '\b': output << "\\b"; break;
                case '\f': output << "\\f"; break;
                case '\n': output << "\\n"; break;
                case '\r': output << "\\r"; break;
                case '\t': output << "\\t"; break;
                default:
                    if (ch < 0x20) output << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(ch);
                    else output << static_cast<char>(ch);
                }
            }
            return output.str();
        }

        std::string JsonString(const std::wstring& value) { return "\"" + JsonEscape(value) + "\""; }

        std::wstring FormatSystemTime(const SYSTEMTIME& time, const std::wstring& suffix)
        {
            wchar_t buffer[80]{};
            swprintf_s(buffer, L"%04u-%02u-%02uT%02u:%02u:%02u.%03u%s", time.wYear, time.wMonth,
                time.wDay, time.wHour, time.wMinute, time.wSecond, time.wMilliseconds, suffix.c_str());
            return buffer;
        }

        std::wstring LocalIsoTime()
        {
            SYSTEMTIME local{}, utc{};
            GetLocalTime(&local);
            GetSystemTime(&utc);
            FILETIME localFile{}, utcFile{};
            SystemTimeToFileTime(&local, &localFile);
            SystemTimeToFileTime(&utc, &utcFile);
            ULARGE_INTEGER localValue{}, utcValue{};
            localValue.LowPart = localFile.dwLowDateTime; localValue.HighPart = localFile.dwHighDateTime;
            utcValue.LowPart = utcFile.dwLowDateTime; utcValue.HighPart = utcFile.dwHighDateTime;
            LONGLONG minutes = (static_cast<LONGLONG>(localValue.QuadPart) - static_cast<LONGLONG>(utcValue.QuadPart)) / 600000000LL;
            const wchar_t sign = minutes < 0 ? L'-' : L'+';
            minutes = llabs(minutes);
            wchar_t suffix[16]{};
            swprintf_s(suffix, L"%c%02lld:%02lld", sign, minutes / 60, minutes % 60);
            return FormatSystemTime(local, suffix);
        }

        std::wstring UtcIsoTime()
        {
            SYSTEMTIME utc{};
            GetSystemTime(&utc);
            return FormatSystemTime(utc, L"Z");
        }

        std::wstring TimestampName()
        {
            SYSTEMTIME local{};
            GetLocalTime(&local);
            wchar_t buffer[40]{};
            swprintf_s(buffer, L"%04u%02u%02u-%02u%02u%02u-%03u", local.wYear, local.wMonth, local.wDay,
                local.wHour, local.wMinute, local.wSecond, local.wMilliseconds);
            return buffer;
        }

        std::wstring DayName()
        {
            SYSTEMTIME local{};
            GetLocalTime(&local);
            wchar_t buffer[20]{};
            swprintf_s(buffer, L"%04u-%02u-%02u", local.wYear, local.wMonth, local.wDay);
            return buffer;
        }

        bool ReadRegistryDword(const wchar_t* name, DWORD& value)
        {
            HKEY key{};
            if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\WindowChronicleLite", 0, KEY_READ, &key) != ERROR_SUCCESS)
                return false;
            DWORD type = 0, size = sizeof(value);
            const LONG result = RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<BYTE*>(&value), &size);
            RegCloseKey(key);
            return result == ERROR_SUCCESS && type == REG_DWORD;
        }

        void WriteRegistryDword(const wchar_t* name, DWORD value)
        {
            HKEY key{};
            if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\WindowChronicleLite", 0, nullptr, 0,
                KEY_SET_VALUE, nullptr, &key, nullptr) == ERROR_SUCCESS)
            {
                RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
                RegCloseKey(key);
            }
        }

        std::wstring ReadWindowTextValue(HWND hwnd)
        {
            const int length = GetWindowTextLengthW(hwnd);
            std::wstring value(static_cast<size_t>(length) + 1, L'\0');
            GetWindowTextW(hwnd, &value[0], length + 1);
            value.resize(wcslen(value.c_str()));
            return value;
        }

        std::wstring ReadClassName(HWND hwnd)
        {
            wchar_t buffer[512]{};
            GetClassNameW(hwnd, buffer, ARRAYSIZE(buffer));
            return buffer;
        }

        std::vector<HWND> EnumerateWindows()
        {
            std::vector<HWND> windows;
            EnumWindows([](HWND hwnd, LPARAM parameter) -> BOOL
            {
                auto& result = *reinterpret_cast<std::vector<HWND>*>(parameter);
                if (!IsWindowVisible(hwnd) || GetWindowTextLengthW(hwnd) <= 0) return TRUE;
                BOOL cloaked = FALSE;
                HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
                if (dwm)
                {
                    using DwmGetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, PVOID, DWORD);
                    auto fn = reinterpret_cast<DwmGetWindowAttributeFn>(GetProcAddress(dwm, "DwmGetWindowAttribute"));
                    if (fn) fn(hwnd, 14, &cloaked, sizeof(cloaked));
                    FreeLibrary(dwm);
                }
                RECT rect{};
                if (cloaked || !GetWindowRect(hwnd, &rect) || rect.right <= rect.left || rect.bottom <= rect.top) return TRUE;
                result.push_back(hwnd);
                return TRUE;
            }, reinterpret_cast<LPARAM>(&windows));
            return windows;
        }

        RectRecord RectFrom(const RECT& rect)
        {
            return { rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top };
        }

        RectRecord VirtualDesktop()
        {
            return { GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN),
                GetSystemMetrics(SM_CXVIRTUALSCREEN), GetSystemMetrics(SM_CYVIRTUALSCREEN) };
        }

        std::wstring ProcessName(DWORD processId)
        {
            std::wstring result = L"unknown";
            HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
            if (process)
            {
                wchar_t path[32768]{};
                DWORD size = ARRAYSIZE(path);
                if (QueryFullProcessImageNameW(process, 0, path, &size)) result = WithoutExtension(FileName(path));
                CloseHandle(process);
            }
            return result;
        }

        std::map<DWORD, std::wstring> ReadProcessCommandLines()
        {
            std::map<DWORD, std::wstring> result;
            IWbemLocator* locator = nullptr;
            IWbemServices* services = nullptr;
            IEnumWbemClassObject* enumerator = nullptr;
            BSTR root = SysAllocString(L"ROOT\\CIMV2");
            BSTR language = SysAllocString(L"WQL");
            BSTR query = SysAllocString(L"SELECT ProcessId, CommandLine FROM Win32_Process");
            if (SUCCEEDED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&locator))) &&
                SUCCEEDED(locator->ConnectServer(root, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &services)) &&
                SUCCEEDED(CoSetProxyBlanket(services, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                    RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE)) &&
                SUCCEEDED(services->ExecQuery(language, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
                    nullptr, &enumerator)))
            {
                while (true)
                {
                    IWbemClassObject* object = nullptr;
                    ULONG returned = 0;
                    if (FAILED(enumerator->Next(2000, 1, &object, &returned)) || returned == 0) break;
                    VARIANT id{}, command{};
                    VariantInit(&id); VariantInit(&command);
                    object->Get(L"ProcessId", 0, &id, nullptr, nullptr);
                    object->Get(L"CommandLine", 0, &command, nullptr, nullptr);
                    DWORD processId = id.vt == VT_I4 || id.vt == VT_UI4 ? id.ulVal : 0;
                    if (processId != 0 && command.vt == VT_BSTR && command.bstrVal) result[processId] = command.bstrVal;
                    VariantClear(&id); VariantClear(&command); object->Release();
                }
            }
            if (enumerator) enumerator->Release();
            if (services) services->Release();
            if (locator) locator->Release();
            SysFreeString(root); SysFreeString(language); SysFreeString(query);
            return result;
        }

        HRESULT DispatchInvoke(IDispatch* dispatch, const wchar_t* name, WORD flags, VARIANT* result,
            VARIANT* arguments = nullptr, UINT argumentCount = 0)
        {
            if (!dispatch) return E_POINTER;
            DISPID id{};
            LPOLESTR mutableName = const_cast<LPOLESTR>(name);
            HRESULT hr = dispatch->GetIDsOfNames(IID_NULL, &mutableName, 1, LOCALE_USER_DEFAULT, &id);
            if (FAILED(hr)) return hr;
            DISPPARAMS parameters{};
            parameters.rgvarg = arguments;
            parameters.cArgs = argumentCount;
            return dispatch->Invoke(id, IID_NULL, LOCALE_USER_DEFAULT, flags, &parameters, result, nullptr, nullptr);
        }

        std::wstring VariantString(const VARIANT& value)
        {
            return value.vt == VT_BSTR && value.bstrVal ? value.bstrVal : L"";
        }

        struct ShellLocation
        {
            std::wstring displayName;
            std::wstring location;
            std::wstring kind;
        };

        std::vector<ShellLocation> ReadShellLocations(HWND explorer)
        {
            std::vector<ShellLocation> result;
            CLSID classId{};
            IDispatch* shell = nullptr;
            IDispatch* windows = nullptr;
            if (FAILED(CLSIDFromProgID(L"Shell.Application", &classId)) ||
                FAILED(CoCreateInstance(classId, nullptr, CLSCTX_LOCAL_SERVER | CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shell))))
                return result;
            VARIANT windowsValue{}; VariantInit(&windowsValue);
            if (SUCCEEDED(DispatchInvoke(shell, L"Windows", DISPATCH_METHOD | DISPATCH_PROPERTYGET, &windowsValue)) &&
                windowsValue.vt == VT_DISPATCH) windows = windowsValue.pdispVal;
            if (!windows) { VariantClear(&windowsValue); shell->Release(); return result; }
            VARIANT countValue{}; VariantInit(&countValue);
            long count = 0;
            if (SUCCEEDED(DispatchInvoke(windows, L"Count", DISPATCH_PROPERTYGET, &countValue)))
                count = countValue.vt == VT_I4 ? countValue.lVal : 0;
            VariantClear(&countValue);
            for (long i = 0; i < count; ++i)
            {
                VARIANT argument{}; VariantInit(&argument); argument.vt = VT_I4; argument.lVal = i;
                VARIANT itemValue{}; VariantInit(&itemValue);
                if (FAILED(DispatchInvoke(windows, L"Item", DISPATCH_METHOD, &itemValue, &argument, 1)) || itemValue.vt != VT_DISPATCH)
                { VariantClear(&itemValue); continue; }
                IDispatch* item = itemValue.pdispVal;
                VARIANT hwndValue{}, nameValue{}, urlValue{};
                VariantInit(&hwndValue); VariantInit(&nameValue); VariantInit(&urlValue);
                DispatchInvoke(item, L"HWND", DISPATCH_PROPERTYGET, &hwndValue);
                LONG_PTR itemHwnd = hwndValue.vt == VT_I4 ? hwndValue.lVal :
                    (hwndValue.vt == VT_I8 ? static_cast<LONG_PTR>(hwndValue.llVal) : 0);
                if (reinterpret_cast<HWND>(itemHwnd) == explorer)
                {
                    DispatchInvoke(item, L"LocationName", DISPATCH_PROPERTYGET, &nameValue);
                    DispatchInvoke(item, L"LocationURL", DISPATCH_PROPERTYGET, &urlValue);
                    ShellLocation location;
                    location.displayName = VariantString(nameValue);
                    const std::wstring url = VariantString(urlValue);
                    if (url.rfind(L"file:", 0) == 0)
                    {
                        wchar_t path[32768]{};
                        DWORD size = ARRAYSIZE(path);
                        if (SUCCEEDED(PathCreateFromUrlW(url.c_str(), path, &size, 0))) location.location = path;
                        else location.location = url;
                        location.kind = L"filesystem";
                    }
                    else if (!url.empty()) { location.location = url; location.kind = L"uri"; }
                    else { location.location = location.displayName; location.kind = L"shell-location"; }
                    result.push_back(location);
                }
                VariantClear(&hwndValue); VariantClear(&nameValue); VariantClear(&urlValue); VariantClear(&itemValue);
            }
            VariantClear(&windowsValue);
            shell->Release();
            return result;
        }

        std::vector<ExplorerTabRecord> ReadAutomationTabs(HWND explorer)
        {
            std::vector<ExplorerTabRecord> result;
            IUIAutomation* automation = nullptr;
            IUIAutomationElement* root = nullptr;
            IUIAutomationCondition* tabListCondition = nullptr;
            IUIAutomationElement* tabList = nullptr;
            IUIAutomationCondition* itemCondition = nullptr;
            IUIAutomationElementArray* items = nullptr;
            if (FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&automation))) ||
                FAILED(automation->ElementFromHandle(explorer, &root))) goto cleanup;
            {
                VARIANT value{}; VariantInit(&value); value.vt = VT_BSTR; value.bstrVal = SysAllocString(L"TabListView");
                automation->CreatePropertyCondition(UIA_AutomationIdPropertyId, value, &tabListCondition);
                VariantClear(&value);
            }
            if (!tabListCondition || FAILED(root->FindFirst(TreeScope_Descendants, tabListCondition, &tabList)) || !tabList) goto cleanup;
            {
                VARIANT value{}; VariantInit(&value); value.vt = VT_I4; value.lVal = UIA_TabItemControlTypeId;
                automation->CreatePropertyCondition(UIA_ControlTypePropertyId, value, &itemCondition);
                VariantClear(&value);
            }
            if (!itemCondition || FAILED(tabList->FindAll(TreeScope_Children, itemCondition, &items)) || !items) goto cleanup;
            {
                int length = 0;
                items->get_Length(&length);
                for (int i = 0; i < length; ++i)
                {
                    IUIAutomationElement* item = nullptr;
                    if (FAILED(items->GetElement(i, &item)) || !item) continue;
                    BSTR name = nullptr;
                    item->get_CurrentName(&name);
                    BOOL selected = FALSE;
                    IUIAutomationSelectionItemPattern* pattern = nullptr;
                    if (SUCCEEDED(item->GetCurrentPatternAs(UIA_SelectionItemPatternId, IID_PPV_ARGS(&pattern))) && pattern)
                    { pattern->get_CurrentIsSelected(&selected); pattern->Release(); }
                    ExplorerTabRecord tab;
                    tab.index = i + 1;
                    tab.displayName = name ? name : L"";
                    tab.location = tab.displayName;
                    tab.locationKind = L"uia-display-name";
                    tab.selected = selected != FALSE;
                    result.push_back(tab);
                    if (name) SysFreeString(name);
                    item->Release();
                }
            }
        cleanup:
            if (items) items->Release();
            if (itemCondition) itemCondition->Release();
            if (tabList) tabList->Release();
            if (tabListCondition) tabListCondition->Release();
            if (root) root->Release();
            if (automation) automation->Release();
            return result;
        }

        std::vector<ExplorerTabRecord> ReadExplorerTabs(HWND explorer)
        {
            auto shells = ReadShellLocations(explorer);
            auto tabs = ReadAutomationTabs(explorer);
            if (tabs.empty())
            {
                for (size_t i = 0; i < shells.size(); ++i)
                    tabs.push_back({ static_cast<int>(i + 1), shells[i].displayName, shells[i].location, shells[i].kind, false });
                return tabs;
            }
            if (tabs.size() == shells.size())
            {
                for (size_t i = 0; i < tabs.size(); ++i)
                { tabs[i].displayName = shells[i].displayName; tabs[i].location = shells[i].location; tabs[i].locationKind = shells[i].kind; }
            }
            else
            {
                std::vector<bool> used(shells.size());
                for (auto& tab : tabs)
                {
                    for (size_t i = 0; i < shells.size(); ++i)
                    {
                        if (!used[i] && (_wcsicmp(tab.displayName.c_str(), shells[i].displayName.c_str()) == 0 ||
                            _wcsicmp(tab.location.c_str(), shells[i].location.c_str()) == 0))
                        {
                            tab.displayName = shells[i].displayName; tab.location = shells[i].location;
                            tab.locationKind = shells[i].kind; used[i] = true; break;
                        }
                    }
                }
            }
            return tabs;
        }

        int JpegEncoder(CLSID& classId)
        {
            UINT count = 0, size = 0;
            GetImageEncodersSize(&count, &size);
            if (!size) return -1;
            std::vector<BYTE> buffer(size);
            auto codecs = reinterpret_cast<ImageCodecInfo*>(buffer.data());
            GetImageEncoders(count, size, codecs);
            for (UINT i = 0; i < count; ++i)
                if (wcscmp(codecs[i].MimeType, L"image/jpeg") == 0) { classId = codecs[i].Clsid; return 0; }
            return -1;
        }

        bool SaveBitmap(HBITMAP bitmap, const std::wstring& path)
        {
            EnsureGdiPlus();
            Bitmap image(bitmap, nullptr);
            CLSID encoder{};
            if (JpegEncoder(encoder) != 0) return false;
            EncoderParameters parameters{};
            parameters.Count = 1;
            ULONG quality = 78;
            parameters.Parameter[0].Guid = EncoderQuality;
            parameters.Parameter[0].Type = EncoderParameterValueTypeLong;
            parameters.Parameter[0].NumberOfValues = 1;
            parameters.Parameter[0].Value = &quality;
            return image.Save(path.c_str(), &encoder, &parameters) == Ok;
        }

        bool IsNearlyBlack(HDC dc, int width, int height)
        {
            int samples = 0, dark = 0;
            const int xStep = max(1, width / 8), yStep = max(1, height / 8);
            for (int y = height / 16; y < height; y += yStep)
                for (int x = width / 16; x < width; x += xStep)
                {
                    const COLORREF color = GetPixel(dc, min(x, width - 1), min(y, height - 1));
                    if (color != CLR_INVALID && GetRValue(color) + GetGValue(color) + GetBValue(color) < 18) ++dark;
                    ++samples;
                }
            // PrintWindow can report success while returning only a title bar over a
            // black client area. Treat that as a failed render so the visible-screen
            // fallback is used instead of saving a misleading black image.
            return samples > 0 && dark * 100 >= samples * 85;
        }

        bool CaptureDesktop(const std::wstring& path)
        {
            const RectRecord bounds = VirtualDesktop();
            if (bounds.width <= 0 || bounds.height <= 0) return false;
            HDC screen = GetDC(nullptr);
            HDC memory = CreateCompatibleDC(screen);
            HBITMAP bitmap = CreateCompatibleBitmap(screen, bounds.width, bounds.height);
            HGDIOBJ old = SelectObject(memory, bitmap);
            const BOOL copied = BitBlt(memory, 0, 0, bounds.width, bounds.height, screen, bounds.x, bounds.y, SRCCOPY | CAPTUREBLT);
            SelectObject(memory, old);
            const bool saved = copied && SaveBitmap(bitmap, path);
            DeleteObject(bitmap); DeleteDC(memory); ReleaseDC(nullptr, screen);
            return saved;
        }

        std::wstring QuoteArgument(const std::wstring& value)
        {
            std::wstring result = L"\"";
            size_t slashes = 0;
            for (wchar_t ch : value)
            {
                if (ch == L'\\') { ++slashes; continue; }
                if (ch == L'"') { result.append(slashes * 2 + 1, L'\\'); result.push_back(L'"'); slashes = 0; continue; }
                result.append(slashes, L'\\'); slashes = 0; result.push_back(ch);
            }
            result.append(slashes * 2, L'\\'); result.push_back(L'"');
            return result;
        }

        int CaptureWindowWorker(HWND hwnd, const std::wstring& outputPath)
        {
            const std::wstring executable = CurrentExecutable();
            std::wstring command = QuoteArgument(executable) + L" --capture-window " +
                std::to_wstring(reinterpret_cast<ULONG_PTR>(hwnd)) + L" " + QuoteArgument(outputPath);
            STARTUPINFOW startup{}; startup.cb = sizeof(startup); startup.dwFlags = STARTF_USESHOWWINDOW; startup.wShowWindow = SW_HIDE;
            PROCESS_INFORMATION process{};
            std::vector<wchar_t> mutableCommand(command.begin(), command.end()); mutableCommand.push_back(L'\0');
            if (!CreateProcessW(nullptr, mutableCommand.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                ParentPath(executable).c_str(), &startup, &process)) return ExitException;
            const DWORD wait = WaitForSingleObject(process.hProcess, 5000);
            DWORD exitCode = ExitException;
            if (wait == WAIT_TIMEOUT) { TerminateProcess(process.hProcess, ExitTimeout); exitCode = ExitTimeout; }
            else GetExitCodeProcess(process.hProcess, &exitCode);
            CloseHandle(process.hThread); CloseHandle(process.hProcess);
            return static_cast<int>(exitCode);
        }

        std::wstring StatusFromExit(int code)
        {
            switch (code)
            {
            case ExitPrintWindow: return L"captured-printwindow";
            case ExitScreenFallback: return L"captured-visible-screen-fallback";
            case ExitInvalidWindow: return L"failed-invalid-window";
            case ExitCaptureFailed: return L"failed-window-did-not-render";
            case ExitException: return L"failed-worker-exception";
            case ExitTimeout: return L"failed-worker-timeout";
            default: return L"failed-worker-exit-" + std::to_wstring(code);
            }
        }

        std::wstring SanitizeName(const std::wstring& value)
        {
            std::wstring result;
            const std::wstring invalid = L"<>:\"/\\|?*";
            for (wchar_t ch : value)
                if (!iswspace(ch) && invalid.find(ch) == std::wstring::npos) result.push_back(ch);
            if (result.empty()) result = L"unknown";
            if (result.size() > 32) result.resize(32);
            return result;
        }

        std::string ManifestJson(const std::wstring& finalDirectory, const std::wstring& capturedLocal,
            const std::wstring& capturedUtc, const RectRecord& desktop, bool hasDesktop,
            const std::vector<WindowRecord>& windows, const std::vector<std::wstring>& warnings)
        {
            std::ostringstream json;
            json << "{\n  \"FormatVersion\": \"1\",\n  \"CapturedAtLocal\": " << JsonString(capturedLocal)
                << ",\n  \"CapturedAtUtc\": " << JsonString(capturedUtc)
                << ",\n  \"SnapshotDirectory\": " << JsonString(finalDirectory)
                << ",\n  \"VirtualDesktop\": {\"X\": " << desktop.x << ", \"Y\": " << desktop.y
                << ", \"Width\": " << desktop.width << ", \"Height\": " << desktop.height << "},\n"
                << "  \"FullDesktopScreenshot\": " << (hasDesktop ? "\"desktop-full.jpg\"" : "null") << ",\n  \"Windows\": [\n";
            for (size_t i = 0; i < windows.size(); ++i)
            {
                const auto& window = windows[i];
                std::wstringstream handle; handle << L"0x" << std::hex << reinterpret_cast<ULONG_PTR>(window.handle);
                json << "    {\"Index\": " << window.index << ", \"Handle\": " << JsonString(handle.str())
                    << ", \"Title\": " << JsonString(window.title) << ", \"ProcessId\": " << window.processId
                    << ", \"ProcessName\": " << JsonString(window.processName)
                    << ", \"ProcessCommandLine\": " << JsonString(window.processCommandLine)
                    << ", \"WindowClass\": " << JsonString(window.windowClass)
                    << ", \"IsMinimized\": " << (window.minimized ? "true" : "false")
                    << ", \"Bounds\": {\"X\": " << window.bounds.x << ", \"Y\": " << window.bounds.y
                    << ", \"Width\": " << window.bounds.width << ", \"Height\": " << window.bounds.height << "}, "
                    << "\"ScreenshotFile\": " << (window.screenshotFile.empty() ? "null" : JsonString(window.screenshotFile))
                    << ", \"ScreenshotStatus\": " << JsonString(window.screenshotStatus) << ", \"ExplorerTabs\": [";
                for (size_t j = 0; j < window.explorerTabs.size(); ++j)
                {
                    const auto& tab = window.explorerTabs[j];
                    if (j) json << ", ";
                    json << "{\"Index\": " << tab.index << ", \"DisplayName\": " << JsonString(tab.displayName)
                        << ", \"Location\": " << JsonString(tab.location) << ", \"LocationKind\": "
                        << JsonString(tab.locationKind) << ", \"IsSelected\": " << (tab.selected ? "true" : "false") << "}";
                }
                json << "]}" << (i + 1 == windows.size() ? "\n" : ",\n");
            }
            json << "  ],\n  \"Warnings\": [";
            for (size_t i = 0; i < warnings.size(); ++i)
            { if (i) json << ", "; json << JsonString(warnings[i]); }
            json << "]\n}\n";
            return json.str();
        }

        void WriteSummary(const std::wstring& path, const std::wstring& capturedLocal, bool hasDesktop,
            const std::vector<WindowRecord>& windows, const std::vector<std::wstring>& warnings)
        {
            std::wstringstream text;
            text << L"窗口足迹记录\r\n时间: " << capturedLocal << L"\r\n全桌面截图: "
                << (hasDesktop ? L"desktop-full.jpg" : L"未生成") << L"\r\n窗口数量: " << windows.size() << L"\r\n\r\n";
            for (const auto& window : windows)
            {
                text << L"[" << std::setw(3) << std::setfill(L'0') << window.index << L"] " << window.processName
                    << L" (" << window.processId << L") 0x" << std::hex << reinterpret_cast<ULONG_PTR>(window.handle) << std::dec << L"\r\n"
                    << L"标题: " << window.title << L"\r\n命令行: " << (window.processCommandLine.empty() ? L"不可用" : window.processCommandLine)
                    << L"\r\n窗口类: " << window.windowClass << L"; 最小化: " << (window.minimized ? L"True" : L"False")
                    << L"; 截图: " << window.screenshotStatus << L"\r\n";
                if (!window.screenshotFile.empty()) text << L"截图文件: " << window.screenshotFile << L"\r\n";
                for (const auto& tab : window.explorerTabs)
                    text << L"资源管理器 Tab " << tab.index << L": " << tab.location << L" (" << tab.locationKind << L")"
                    << (tab.selected ? L" [当前]" : L"") << L"\r\n";
                text << L"\r\n";
            }
            if (!warnings.empty())
            {
                text << L"警告:\r\n";
                for (const auto& warning : warnings) text << L"- " << warning << L"\r\n";
            }
            WriteUtf8File(path, ToUtf8(text.str()), true);
        }

        bool DeleteTree(const std::wstring& root)
        {
            WIN32_FIND_DATAW data{};
            HANDLE find = FindFirstFileW(Combine(root, L"*").c_str(), &data);
            if (find != INVALID_HANDLE_VALUE)
            {
                do
                {
                    if (wcscmp(data.cFileName, L".") == 0 || wcscmp(data.cFileName, L"..") == 0) continue;
                    const std::wstring child = Combine(root, data.cFileName);
                    if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
                    {
                        if ((data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) RemoveDirectoryW(child.c_str());
                        else DeleteTree(child);
                    }
                    else
                    {
                        SetFileAttributesW(child.c_str(), FILE_ATTRIBUTE_NORMAL);
                        DeleteFileW(child.c_str());
                    }
                } while (FindNextFileW(find, &data));
                FindClose(find);
            }
            SetFileAttributesW(root.c_str(), FILE_ATTRIBUTE_NORMAL);
            return RemoveDirectoryW(root.c_str()) != FALSE;
        }

        bool ParseDay(const std::wstring& name, SYSTEMTIME& value)
        {
            unsigned y = 0, m = 0, d = 0; wchar_t extra = 0;
            if (swscanf_s(name.c_str(), L"%4u-%2u-%2u%c", &y, &m, &d, &extra, 1) != 3) return false;
            value = {}; value.wYear = static_cast<WORD>(y); value.wMonth = static_cast<WORD>(m); value.wDay = static_cast<WORD>(d); value.wHour = 12;
            FILETIME test{};
            return SystemTimeToFileTime(&value, &test) != FALSE;
        }
    }

    const AppPaths& Paths()
    {
        static const AppPaths paths = []
        {
            wchar_t localAppData[MAX_PATH]{};
            SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, localAppData);
            AppPaths value;
            value.root = Combine(localAppData, L"WindowChronicleLite");
            value.records = Combine(value.root, L"Records");
            value.state = Combine(value.root, L"State");
            value.logs = Combine(value.root, L"Logs");
            value.installedApp = Combine(value.root, L"App");
            value.installedExe = Combine(value.installedApp, L"WindowChronicleLite.exe");
            value.sessionMarker = Combine(value.state, L"running.marker");
            value.lastSnapshot = Combine(value.state, L"last-snapshot.txt");
            return value;
        }();
        return paths;
    }

    std::wstring CurrentExecutable()
    {
        std::wstring value(32768, L'\0');
        DWORD length = GetModuleFileNameW(nullptr, &value[0], static_cast<DWORD>(value.size()));
        value.resize(length);
        return value;
    }

    bool EnsureDirectory(const std::wstring& path)
    {
        return SHCreateDirectoryExW(nullptr, path.c_str(), nullptr) == ERROR_SUCCESS || GetLastError() == ERROR_ALREADY_EXISTS || DirectoryExists(path);
    }

    bool FileExists(const std::wstring& path)
    {
        const DWORD attributes = GetFileAttributesW(path.c_str());
        return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
    }

    bool DirectoryExists(const std::wstring& path)
    {
        const DWORD attributes = GetFileAttributesW(path.c_str());
        return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    }

    std::wstring Combine(const std::wstring& left, const std::wstring& right)
    {
        if (left.empty()) return right;
        if (right.empty()) return left;
        return left.back() == L'\\' || left.back() == L'/' ? left + right : left + L"\\" + right;
    }

    std::string ToUtf8(const std::wstring& value)
    {
        if (value.empty()) return {};
        const int size = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
        std::string result(size, '\0');
        WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), &result[0], size, nullptr, nullptr);
        return result;
    }

    std::wstring FromUtf8(const std::string& value)
    {
        if (value.empty()) return {};
        const int size = MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
        std::wstring result(size, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), &result[0], size);
        return result;
    }

    std::wstring ReadUtf8File(const std::wstring& path)
    {
        HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (file == INVALID_HANDLE_VALUE) return L"";
        LARGE_INTEGER size{};
        if (!GetFileSizeEx(file, &size) || size.QuadPart > 32LL * 1024 * 1024) { CloseHandle(file); return L""; }
        std::string data(static_cast<size_t>(size.QuadPart), '\0');
        DWORD read = 0;
        if (!data.empty()) ReadFile(file, &data[0], static_cast<DWORD>(data.size()), &read, nullptr);
        CloseHandle(file); data.resize(read);
        if (data.size() >= 3 && static_cast<unsigned char>(data[0]) == 0xEF && static_cast<unsigned char>(data[1]) == 0xBB && static_cast<unsigned char>(data[2]) == 0xBF)
            data.erase(0, 3);
        return FromUtf8(data);
    }

    bool WriteUtf8File(const std::wstring& path, const std::string& value, bool bom)
    {
        EnsureDirectory(ParentPath(path));
        HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return false;
        DWORD written = 0;
        if (bom) { const BYTE marker[] = { 0xEF, 0xBB, 0xBF }; WriteFile(file, marker, sizeof(marker), &written, nullptr); }
        const BOOL ok = value.empty() || WriteFile(file, value.data(), static_cast<DWORD>(value.size()), &written, nullptr);
        FlushFileBuffers(file); CloseHandle(file);
        return ok != FALSE;
    }

    void Log(const std::wstring& message)
    {
        std::lock_guard<std::mutex> lock(logMutex);
        EnsureDirectory(Paths().logs);
        SYSTEMTIME local{}; GetLocalTime(&local);
        wchar_t name[40]{}, timestamp[80]{};
        swprintf_s(name, L"app-%04u-%02u-%02u.log", local.wYear, local.wMonth, local.wDay);
        swprintf_s(timestamp, L"%04u-%02u-%02u %02u:%02u:%02u.%03u ", local.wYear, local.wMonth, local.wDay,
            local.wHour, local.wMinute, local.wSecond, local.wMilliseconds);
        const std::string line = ToUtf8(timestamp + message + L"\r\n");
        HANDLE file = CreateFileW(Combine(Paths().logs, name).c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, 0, nullptr);
        if (file != INVALID_HANDLE_VALUE) { DWORD written = 0; WriteFile(file, line.data(), static_cast<DWORD>(line.size()), &written, nullptr); CloseHandle(file); }
    }

    Settings LoadSettings()
    {
        Settings settings;
        DWORD value = 0;
        if (ReadRegistryDword(L"CaptureIntervalMinutes", value)) settings.intervalMinutes = max(1, min(1440, static_cast<int>(value)));
        if (ReadRegistryDword(L"RetentionDays", value)) settings.retentionDays = max(0, min(3650, static_cast<int>(value)));
        if (ReadRegistryDword(L"BlockEndSession", value)) settings.blockEndSession = value != 0;
        if (ReadRegistryDword(L"MinimizeToTray", value)) settings.minimizeToTray = value != 0;
        if (ReadRegistryDword(L"Language", value)) settings.language = max(0, min(2, static_cast<int>(value)));
        return settings;
    }

    void SaveInterval(int minutes) { WriteRegistryDword(L"CaptureIntervalMinutes", max(1, min(1440, minutes))); }
    void SaveRetention(int days) { WriteRegistryDword(L"RetentionDays", max(0, min(3650, days))); }
    void SaveBlockEndSession(bool enabled) { WriteRegistryDword(L"BlockEndSession", enabled ? 1 : 0); }
    void SaveMinimizeToTray(bool enabled) { WriteRegistryDword(L"MinimizeToTray", enabled ? 1 : 0); }
    void SaveLanguage(int language) { WriteRegistryDword(L"Language", max(0, min(2, language))); }

    bool IsStartupEnabled()
    {
        HKEY key{};
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ, &key) != ERROR_SUCCESS) return false;
        wchar_t value[32768]{}; DWORD type = 0, size = sizeof(value);
        const bool enabled = RegQueryValueExW(key, L"WindowChronicleLite", nullptr, &type, reinterpret_cast<BYTE*>(value), &size) == ERROR_SUCCESS && type == REG_SZ;
        RegCloseKey(key); return enabled;
    }

    void SetStartupEnabled(bool enabled)
    {
        HKEY key{};
        if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, nullptr, 0,
            KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) return;
        if (enabled)
        {
            const std::wstring command = L"\"" + CurrentExecutable() + L"\" --startup";
            RegSetValueExW(key, L"WindowChronicleLite", 0, REG_SZ, reinterpret_cast<const BYTE*>(command.c_str()),
                static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
        }
        else RegDeleteValueW(key, L"WindowChronicleLite");
        RegCloseKey(key);
        WriteRegistryDword(L"StartupPreferenceInitialized", 1);
        WriteRegistryDword(L"StartupEnabled", enabled ? 1 : 0);
    }

    void EnsureStartupPreference()
    {
        DWORD initialized = 0;
        DWORD enabled = 1;
        const bool hasPreference = ReadRegistryDword(L"StartupPreferenceInitialized", initialized) &&
            ReadRegistryDword(L"StartupEnabled", enabled);

        // Older builds did not persist the user's intent separately. Migrate them
        // to the required default (enabled); after that, an explicit UI choice is
        // preserved even if another program removes the Run value.
        SetStartupEnabled(!hasPreference || enabled != 0);
    }

    void ShowExistingWindow()
    {
        // 窗口可能正藏在通知区域里，SW_SHOW 之后才谈得上还原。
        HWND window = FindWindowW(L"WindowChronicleLiteNativeWindow", nullptr);
        if (window) { ShowWindow(window, SW_SHOW); ShowWindow(window, SW_RESTORE); SetForegroundWindow(window); }
    }

    void OpenFolder(const std::wstring& path)
    {
        EnsureDirectory(path);
        ShellExecuteW(nullptr, L"open", L"explorer.exe", QuoteArgument(path).c_str(), nullptr, SW_SHOWNORMAL);
    }

    SessionInfo StartSession()
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        EnsureDirectory(Paths().state);
        SessionInfo info;
        info.previousRunWasUnclean = FileExists(Paths().sessionMarker);
        if (FileExists(Paths().lastSnapshot))
        {
            info.lastSnapshotPath = Trim(ReadUtf8File(Paths().lastSnapshot));
            if (!DirectoryExists(info.lastSnapshotPath)) info.lastSnapshotPath.clear();
        }
        std::wstringstream marker;
        marker << L"pid=" << GetCurrentProcessId() << L"\r\nstartedLocal=" << LocalIsoTime()
            << L"\r\nexecutable=" << CurrentExecutable() << L"\r\n";
        WriteUtf8File(Paths().sessionMarker, ToUtf8(marker.str()));
        sessionStarted = true; sessionCleaned = false;
        return info;
    }

    void MarkCleanExit()
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        if (!sessionStarted || sessionCleaned) return;
        DeleteFileW(Paths().sessionMarker.c_str());
        sessionCleaned = true;
    }

    void SaveLastSnapshot(const std::wstring& path)
    {
        EnsureDirectory(Paths().state);
        WriteUtf8File(Paths().lastSnapshot, ToUtf8(path));
    }

    int CaptureWindowImage(HWND hwnd, const std::wstring& outputPath)
    {
        RECT bounds{};
        if (!GetWindowRect(hwnd, &bounds)) return ExitInvalidWindow;
        const int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
        if (width <= 0 || height <= 0 || width > 20000 || height > 20000 || static_cast<ULONGLONG>(width) * height > 160000000ULL)
            return ExitInvalidWindow;
        EnsureDirectory(ParentPath(outputPath));
        HDC screen = GetDC(nullptr);
        HDC memory = CreateCompatibleDC(screen);
        HBITMAP bitmap = CreateCompatibleBitmap(screen, width, height);
        HGDIOBJ old = SelectObject(memory, bitmap);
        PatBlt(memory, 0, 0, width, height, BLACKNESS);
        bool printed = PrintWindow(hwnd, memory, 2) != FALSE;
        if (printed && IsNearlyBlack(memory, width, height)) printed = false;
        int result = ExitPrintWindow;
        if (!printed)
        {
            const RectRecord desktop = VirtualDesktop();
            RECT visible{ max(bounds.left, desktop.x), max(bounds.top, desktop.y),
                min(bounds.right, desktop.x + desktop.width), min(bounds.bottom, desktop.y + desktop.height) };
            if (IsIconic(hwnd) || visible.right <= visible.left || visible.bottom <= visible.top ||
                !BitBlt(memory, visible.left - bounds.left, visible.top - bounds.top, visible.right - visible.left,
                    visible.bottom - visible.top, screen, visible.left, visible.top, SRCCOPY | CAPTUREBLT)) result = ExitCaptureFailed;
            else result = ExitScreenFallback;
        }
        SelectObject(memory, old);
        if (result != ExitCaptureFailed && !SaveBitmap(bitmap, outputPath)) result = ExitException;
        DeleteObject(bitmap); DeleteDC(memory); ReleaseDC(nullptr, screen);
        return result;
    }

    CaptureResult CaptureOnce(const std::wstring& recordsRoot, bool updateApplicationState)
    {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const std::wstring capturedLocal = LocalIsoTime(), capturedUtc = UtcIsoTime();
        const std::wstring dayRoot = Combine(recordsRoot, DayName());
        EnsureDirectory(dayRoot);
        std::wstring finalDirectory = Combine(dayRoot, TimestampName());
        if (DirectoryExists(finalDirectory) || DirectoryExists(finalDirectory + L".partial"))
            finalDirectory += L"-" + std::to_wstring(GetTickCount() % 1000000);
        const std::wstring partialDirectory = finalDirectory + L".partial";
        EnsureDirectory(partialDirectory);
        const RectRecord desktop = VirtualDesktop();
        std::vector<std::wstring> warnings;
        ULARGE_INTEGER available{}, total{}, freeTotal{};
        bool captureImages = !GetDiskFreeSpaceExW(partialDirectory.c_str(), &available, &total, &freeTotal) || available.QuadPart >= MinimumFreeBytes;
        if (!captureImages) warnings.push_back(L"可用空间低于 512 MB，已保留标题和路径记录但跳过截图。");
        int screenshotCount = 0;
        bool desktopCaptured = false;
        if (captureImages)
        {
            desktopCaptured = CaptureDesktop(Combine(partialDirectory, L"desktop-full.jpg"));
            if (desktopCaptured) ++screenshotCount;
            else warnings.push_back(L"全桌面截图失败。");
        }

        const auto commandLines = ReadProcessCommandLines();
        const auto handles = EnumerateWindows();
        std::vector<WindowRecord> windows;
        if (captureImages) EnsureDirectory(Combine(partialDirectory, L"windows"));
        int index = 0;
        for (HWND hwnd : handles)
        {
            WindowRecord record;
            record.index = ++index; record.handle = hwnd; record.title = ReadWindowTextValue(hwnd);
            GetWindowThreadProcessId(hwnd, &record.processId);
            record.processName = ProcessName(record.processId);
            const auto command = commandLines.find(record.processId);
            if (command != commandLines.end()) record.processCommandLine = command->second;
            record.windowClass = ReadClassName(hwnd); record.minimized = IsIconic(hwnd) != FALSE;
            RECT rect{}; GetWindowRect(hwnd, &rect); record.bounds = RectFrom(rect);
            if (_wcsicmp(record.windowClass.c_str(), L"CabinetWClass") == 0 || _wcsicmp(record.windowClass.c_str(), L"ExploreWClass") == 0)
                record.explorerTabs = ReadExplorerTabs(hwnd);
            if (captureImages)
            {
                std::wstring relative = L"windows\\window_";
                wchar_t number[10]{}; swprintf_s(number, L"%03d", record.index);
                relative += number + std::wstring(L"_") + SanitizeName(record.processName) + L"_" + std::to_wstring(record.processId) + L".jpg";
                const std::wstring full = Combine(partialDirectory, relative);
                const int code = CaptureWindowWorker(hwnd, full);
                record.screenshotStatus = StatusFromExit(code);
                if (FileExists(full))
                {
                    std::replace(relative.begin(), relative.end(), L'\\', L'/');
                    record.screenshotFile = relative; ++screenshotCount;
                }
            }
            else record.screenshotStatus = L"skipped-low-disk-space";
            windows.push_back(record);
        }

        WriteSummary(Combine(partialDirectory, L"windows.txt"), capturedLocal, desktopCaptured, windows, warnings);
        WriteUtf8File(Combine(partialDirectory, L"snapshot.json"),
            ManifestJson(finalDirectory, capturedLocal, capturedUtc, desktop, desktopCaptured, windows, warnings));
        MoveFileExW(partialDirectory.c_str(), finalDirectory.c_str(), MOVEFILE_WRITE_THROUGH);
        if (updateApplicationState)
        {
            SaveLastSnapshot(finalDirectory);
            CleanupHistory(recordsRoot, LoadSettings().retentionDays);
        }
        CaptureResult result;
        result.directoryPath = finalDirectory; result.windowCount = static_cast<int>(windows.size()); result.screenshotCount = screenshotCount;
        for (const auto& window : windows) result.explorerTabCount += static_cast<int>(window.explorerTabs.size());
        result.warnings = warnings;
        if (SUCCEEDED(com)) CoUninitialize();
        return result;
    }

    void WriteSelfTestResult(const std::wstring& root, const CaptureResult& result)
    {
        std::ostringstream json;
        json << "{\n  \"DirectoryPath\": " << JsonString(result.directoryPath) << ",\n  \"WindowCount\": " << result.windowCount
            << ",\n  \"ScreenshotCount\": " << result.screenshotCount << ",\n  \"ExplorerTabCount\": " << result.explorerTabCount << ",\n  \"Warnings\": [";
        for (size_t i = 0; i < result.warnings.size(); ++i) { if (i) json << ", "; json << JsonString(result.warnings[i]); }
        json << "]\n}\n";
        WriteUtf8File(Combine(root, L"self-test-result.json"), json.str());
    }

    std::vector<HistoryEntry> ListHistory(const std::wstring& recordsRoot, size_t maximum)
    {
        std::vector<HistoryEntry> entries;
        WIN32_FIND_DATAW day{};
        HANDLE days = FindFirstFileW(Combine(recordsRoot, L"*").c_str(), &day);
        if (days == INVALID_HANDLE_VALUE) return entries;
        do
        {
            if ((day.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) continue;
            SYSTEMTIME parsed{};
            if (!ParseDay(day.cFileName, parsed)) continue;
            const std::wstring dayPath = Combine(recordsRoot, day.cFileName);
            WIN32_FIND_DATAW snapshot{};
            HANDLE snapshots = FindFirstFileW(Combine(dayPath, L"*").c_str(), &snapshot);
            if (snapshots == INVALID_HANDLE_VALUE) continue;
            do
            {
                if ((snapshot.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 || wcscmp(snapshot.cFileName, L".") == 0 ||
                    wcscmp(snapshot.cFileName, L"..") == 0 || wcsstr(snapshot.cFileName, L".partial")) continue;
                const std::wstring path = Combine(dayPath, snapshot.cFileName);
                if (FileExists(Combine(path, L"snapshot.json")) || FileExists(Combine(path, L"windows.txt")))
                    entries.push_back({ path, std::wstring(day.cFileName) + L"  " + snapshot.cFileName });
            } while (FindNextFileW(snapshots, &snapshot));
            FindClose(snapshots);
        } while (FindNextFileW(days, &day));
        FindClose(days);
        std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return _wcsicmp(a.directoryPath.c_str(), b.directoryPath.c_str()) > 0; });
        if (entries.size() > maximum) entries.resize(maximum);
        return entries;
    }

    int CleanupHistory(const std::wstring& recordsRoot, int retentionDays)
    {
        if (retentionDays <= 0 || !DirectoryExists(recordsRoot)) return 0;
        SYSTEMTIME today{}; GetLocalTime(&today); today.wHour = 12; today.wMinute = today.wSecond = today.wMilliseconds = 0;
        FILETIME todayFile{}; SystemTimeToFileTime(&today, &todayFile);
        ULARGE_INTEGER cutoff{}; cutoff.LowPart = todayFile.dwLowDateTime; cutoff.HighPart = todayFile.dwHighDateTime;
        cutoff.QuadPart -= static_cast<ULONGLONG>(retentionDays - 1) * 24ULL * 60ULL * 60ULL * 10000000ULL;
        int removed = 0;
        WIN32_FIND_DATAW data{};
        HANDLE find = FindFirstFileW(Combine(recordsRoot, L"*").c_str(), &data);
        if (find == INVALID_HANDLE_VALUE) return 0;
        do
        {
            if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) continue;
            SYSTEMTIME day{};
            if (!ParseDay(data.cFileName, day)) continue;
            FILETIME dayFile{}; SystemTimeToFileTime(&day, &dayFile);
            ULARGE_INTEGER dayValue{}; dayValue.LowPart = dayFile.dwLowDateTime; dayValue.HighPart = dayFile.dwHighDateTime;
            if (dayValue.QuadPart < cutoff.QuadPart)
            {
                const std::wstring path = Combine(recordsRoot, data.cFileName);
                if (DeleteTree(path)) { ++removed; Log(L"按保留期清理历史目录: " + path); }
            }
        } while (FindNextFileW(find, &data));
        FindClose(find);
        return removed;
    }
}
