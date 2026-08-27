#include "Strings.h"

#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>

#include <cstdio>

namespace Chronicle::Ui
{
    namespace
    {
        struct Entry
        {
            const wchar_t* en;
            const wchar_t* zh;
        };

        // 顺序必须与 Str 枚举完全一致，末尾的 static_assert 会守住这一点。
        const Entry kTable[] = {
            { L"Window Chronicle Lite",                 L"窗口足迹 Lite" },
            { L"Local work-session recorder",           L"本机工作现场定时记录器" },

            { L"Recording",                             L"记录中" },
            { L"Capturing",                             L"正在记录" },
            { L"Paused",                                L"已暂停" },
            { L"Last capture failed",                   L"上次记录失败" },
            { L"Saving the desktop, windows and Explorer tabs",
              L"正在保存当前桌面、窗口与资源管理器标签" },
            { L"Scheduled capture stopped; resume any time",
              L"定时记录已停止，随时可以继续" },
            { L"Every %d minutes",                      L"每 %d 分钟自动保存" },
            { L"  ·  next in %s",                       L"  ·  下次 %s" },
            { L"%llu min %02llu s",                     L"%llu 分 %02llu 秒后" },
            { L"%llu s",                                L"%llu 秒后" },
            { L"starting now",                          L"即将开始" },
            { L"  ·  %d items limited",                 L"  ·  %d 项读取受限" },

            { L"Capture now",                           L"立即记录" },
            { L"Pause",                                 L"暂停" },
            { L"Resume",                                L"继续" },
            { L"Open folder",                           L"打开目录" },
            { L"Browse records",                        L"浏览记录" },
            { L"View original",                         L"查看原图" },

            { L"Last capture",                          L"最近记录" },
            { L"Windows",                               L"窗口" },
            { L"Screenshots",                           L"截图" },
            { L"Explorer tabs",                         L"Explorer Tab" },
            { L"Local time",                            L"本机时间" },
            { L"Visible top-level windows",             L"可见顶层窗口" },
            { L"Includes one full desktop",             L"含一张全桌面" },
            { L"All tab paths",                         L"所有标签路径" },
            { L"None",                                  L"尚无" },

            { L"Capture settings",                      L"记录设置" },
            { L"Capture interval",                      L"记录频率" },
            { L"How often the current work session is saved",
              L"每隔多久保存一次当前工作现场" },
            { L"minutes",                               L"分钟" },
            { L"Automatic cleanup",                     L"自动清理" },
            { L"Records past the retention period are deleted after the next capture; 0 keeps everything",
              L"超出保留期的记录会在下次记录后删除，0 表示永久保留" },
            { L"days",                                  L"天" },
            { L"Start when you sign in",                L"登录后自动启动" },
            { L"Keep recording in the background after Windows sign-in",
              L"开机登录 Windows 后在后台继续记录" },
            { L"Close to the notification area",        L"关闭时最小化到托盘" },
            { L"Closing the window keeps recording in the background instead of exiting",
              L"关闭窗口后继续在后台记录，而不是退出程序" },
            { L"Block shutdown, restart and sign-out",  L"阻止关机、重启和注销" },
            { L"Only ordinary end-session requests can be refused; a forced shutdown still proceeds",
              L"只能拒绝普通的会话结束请求，无法阻止强制关机" },
            { L"Language",                              L"界面语言" },
            { L"Takes effect immediately",              L"切换后立即生效" },
            { L"System",                                L"跟随系统" },
            { L"English",                               L"English" },
            { L"简体中文",                              L"简体中文" },

            { L"Where records are saved",               L"记录保存位置" },
            { L"Screenshots and structured data are written to this computer only and are never uploaded.",
              L"所有截图与结构化数据只写入本机，不会上传任何位置。" },
            { L"Each record contains desktop-full.jpg, snapshot.json, windows.txt and one screenshot per window.",
              L"每次记录包含 desktop-full.jpg、snapshot.json、windows.txt 与逐窗口截图。" },

            { L"Record browser",                        L"记录浏览器" },
            { L"Restore work session",                  L"恢复工作现场" },
            { L"The previous run did not exit cleanly. Below is the last work session saved before it stopped.",
              L"上次运行未正常结束，下面是崩溃前最后保存的工作现场。" },
            { L"Records",                               L"记录" },
            { L"Windows",                               L"窗口" },
            { L"Details",                               L"详情" },
            { L"Full desktop",                          L"全桌面" },
            { L"Complete virtual desktop screenshot",   L"完整虚拟桌面截图" },
            { L"No screenshot for this item",           L"该条目没有可用截图" },
            { L"No records to browse yet. Come back once the first capture finishes.",
              L"还没有可浏览的记录。第一次记录完成后就能在这里回看。" },
            { L"%d windows",                            L"%d 个窗口" },
            { L"%d Explorer tabs",                      L"%d 个 Explorer Tab" },

            { L"Captured at",                           L"记录时间" },
            { L"Windows",                               L"窗口" },
            { L"Screenshots",                           L"截图" },
            { L"Explorer tabs",                         L"Explorer Tab" },
            { L"Directory",                             L"目录" },
            { L"Title",                                 L"标题" },
            { L"Process",                               L"进程" },
            { L"Command line",                          L"命令行" },
            { L"Window class",                          L"窗口类" },
            { L"Position and size",                     L"位置与尺寸" },
            { L"Screenshot status",                     L"截图状态" },
            { L"at",                                    L"位于" },
            { L"Unknown",                               L"未知" },
            { L"(no title)",                            L"（无标题）" },
            { L"Not readable",                          L"不可读取" },
            { L"Unnamed",                               L"未命名" },
            { L"Path not readable",                     L"路径不可读取" },
            { L"minimized",                             L"已最小化" },
            { L"Unknown process",                       L"未知进程" },

            { L"Open Window Chronicle Lite",            L"打开窗口足迹 Lite" },
            { L"Capture now",                           L"立即记录" },
            { L"Exit",                                  L"退出" },
            { L"Still recording",                       L"仍在后台记录" },
            { L"Window Chronicle Lite moved to the notification area and keeps recording.",
              L"窗口足迹 Lite 已最小化到通知区域，仍在继续记录。" },

            { L"Window Chronicle is protecting the current work session. Turn the switch off in the app first.",
              L"窗口足迹正在保护当前工作现场。请先在应用中关闭此开关。" },
            { L"Capture failed: ",                      L"记录失败：" },
        };

        static_assert(sizeof(kTable) / sizeof(kTable[0]) == static_cast<size_t>(Str::Count),
            "Strings.cpp 的词条数量与 Str 枚举不一致");

        Language g_preference = Language::Auto;
        bool g_chinese = false;

        bool SystemPrefersChinese()
        {
            return PRIMARYLANGID(LANGIDFROMLCID(GetUserDefaultUILanguage())) == LANG_CHINESE;
        }
    }

    void SetLanguage(Language preference)
    {
        g_preference = preference;
        switch (preference)
        {
        case Language::English: g_chinese = false; break;
        case Language::Chinese: g_chinese = true; break;
        case Language::Auto:    g_chinese = SystemPrefersChinese(); break;
        }
    }

    Language CurrentLanguagePreference()
    {
        return g_preference;
    }

    bool UsingChinese()
    {
        return g_chinese;
    }

    const wchar_t* S(Str id)
    {
        const size_t index = static_cast<size_t>(id);
        if (index >= static_cast<size_t>(Str::Count))
            return L"";
        const Entry& entry = kTable[index];
        return g_chinese ? entry.zh : entry.en;
    }

    std::wstring Format(Str id, int value)
    {
        wchar_t buffer[512]{};
        _snwprintf_s(buffer, _TRUNCATE, S(id), value);
        return buffer;
    }

    std::wstring Format(Str id, const std::wstring& value)
    {
        wchar_t buffer[1024]{};
        _snwprintf_s(buffer, _TRUNCATE, S(id), value.c_str());
        return buffer;
    }

    std::wstring FormatCountdown(unsigned long long minutes, unsigned long long seconds)
    {
        wchar_t buffer[128]{};
        if (minutes > 0)
            _snwprintf_s(buffer, _TRUNCATE, S(Str::CountdownMinutes), minutes, seconds);
        else
            _snwprintf_s(buffer, _TRUNCATE, S(Str::CountdownSeconds), seconds);
        return buffer;
    }
}
