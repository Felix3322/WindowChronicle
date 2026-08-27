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
#include <string>
#include <vector>
#include <map>
#include <atomic>

namespace Chronicle
{
    struct RectRecord
    {
        int x = 0;
        int y = 0;
        int width = 0;
        int height = 0;
    };

    struct ExplorerTabRecord
    {
        int index = 0;
        std::wstring displayName;
        std::wstring location;
        std::wstring locationKind;
        bool selected = false;
    };

    struct WindowRecord
    {
        int index = 0;
        HWND handle = nullptr;
        std::wstring title;
        DWORD processId = 0;
        std::wstring processName;
        std::wstring processCommandLine;
        std::wstring windowClass;
        bool minimized = false;
        RectRecord bounds;
        std::wstring screenshotFile;
        std::wstring screenshotStatus;
        std::vector<ExplorerTabRecord> explorerTabs;
    };

    struct CaptureResult
    {
        std::wstring directoryPath;
        int windowCount = 0;
        int screenshotCount = 0;
        int explorerTabCount = 0;
        std::vector<std::wstring> warnings;
    };

    struct AppPaths
    {
        std::wstring root;
        std::wstring records;
        std::wstring state;
        std::wstring logs;
        std::wstring installedApp;
        std::wstring installedExe;
        std::wstring sessionMarker;
        std::wstring lastSnapshot;
    };

    struct Settings
    {
        int intervalMinutes = 5;
        int retentionDays = 0;
        bool blockEndSession = false;
        bool minimizeToTray = true;
        int language = 0; // 0 = 跟随系统，1 = English，2 = 简体中文
    };

    struct SessionInfo
    {
        bool previousRunWasUnclean = false;
        std::wstring lastSnapshotPath;
    };

    struct HistoryEntry
    {
        std::wstring directoryPath;
        std::wstring displayName;
    };

    const AppPaths& Paths();
    std::wstring CurrentExecutable();
    bool EnsureDirectory(const std::wstring& path);
    bool FileExists(const std::wstring& path);
    bool DirectoryExists(const std::wstring& path);
    std::wstring Combine(const std::wstring& left, const std::wstring& right);
    std::string ToUtf8(const std::wstring& value);
    std::wstring FromUtf8(const std::string& value);
    std::wstring ReadUtf8File(const std::wstring& path);
    bool WriteUtf8File(const std::wstring& path, const std::string& value, bool bom = false);
    void Log(const std::wstring& message);

    Settings LoadSettings();
    void SaveInterval(int minutes);
    void SaveRetention(int days);
    void SaveBlockEndSession(bool enabled);
    void SaveMinimizeToTray(bool enabled);
    void SaveLanguage(int language);
    bool IsStartupEnabled();
    void SetStartupEnabled(bool enabled);
    void EnsureStartupPreference();
    void ShowExistingWindow();
    void OpenFolder(const std::wstring& path);

    SessionInfo StartSession();
    void MarkCleanExit();
    void SaveLastSnapshot(const std::wstring& path);

    CaptureResult CaptureOnce(const std::wstring& recordsRoot, bool updateApplicationState);
    int CaptureWindowImage(HWND hwnd, const std::wstring& outputPath);
    void WriteSelfTestResult(const std::wstring& root, const CaptureResult& result);

    std::vector<HistoryEntry> ListHistory(const std::wstring& recordsRoot, size_t maximum = 200);
    int CleanupHistory(const std::wstring& recordsRoot, int retentionDays);
}
