#pragma once

#include "WindowChronicleLite.h"
#include "Theme.h"

#include <string>

namespace Chronicle::Ui
{
    // 预览窗口在 Preview.cpp 中实现，与主窗口共享同一份配色。
    bool RegisterPreviewClass(HINSTANCE instance);
    void ShowPreviewWindow(HWND owner, const std::wstring& recordsRoot, bool recovery,
        const std::wstring& requestedDirectory);
    HWND PreviewWindowHandle();
    void ClosePreviewWindow();
    void RefreshPreviewTheme();

    // 冒烟测试钩子：选中第一个带 Explorer Tab 的窗口条目，并回报布局摘要。
    bool SelectPreviewSmokeItem();
    std::string PreviewSmokeSummary();

    // 记录目录名形如 yyyyMMdd-HHmmss-fff，转成 HH:mm 或 HH:mm:ss。
    std::wstring FormatSnapshotTime(const std::wstring& snapshotDirectory, bool withSeconds);
    // 记录目录的上一级即当天目录，名字形如 yyyy-MM-dd。
    std::wstring SnapshotDay(const std::wstring& snapshotDirectory);
    // snapshot.json 里的 CapturedAtLocal 是 ISO 8601，展示成 yyyy-MM-dd HH:mm:ss。
    std::wstring FormatIsoTimestamp(const std::wstring& iso);

    struct SnapshotCounts
    {
        bool valid = false;
        int windows = 0;
        int screenshots = 0;
        int explorerTabs = 0;
    };

    // 读取一条已有记录的统计，用于主窗口在启动时回填指标卡。
    SnapshotCounts ReadSnapshotCounts(const std::wstring& snapshotDirectory);
}
