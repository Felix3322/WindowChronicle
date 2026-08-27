#pragma once

#include <string>

namespace Chronicle::Ui
{
    // 界面语言。Auto 会读系统 UI 语言，识别为中文时用中文，其余一律英文。
    enum class Language
    {
        Auto = 0,
        English = 1,
        Chinese = 2
    };

    // 词条。新增语言只需在 Strings.cpp 的表里补一列。
    enum class Str
    {
        AppName,
        AppSubtitle,

        StatusRecording,
        StatusCapturing,
        StatusPaused,
        StatusFailed,
        DetailCapturing,
        DetailPaused,
        DetailEveryMinutes,
        DetailNextIn,
        CountdownMinutes,
        CountdownSeconds,
        CountdownSoon,
        WarningsSuffix,

        ButtonCaptureNow,
        ButtonPause,
        ButtonResume,
        ButtonOpenFolder,
        ButtonBrowse,
        ButtonViewOriginal,

        MetricLastCapture,
        MetricWindows,
        MetricScreenshots,
        MetricTabs,
        MetricHintLocalTime,
        MetricHintTopLevel,
        MetricHintDesktop,
        MetricHintTabPaths,
        MetricNone,

        SectionSettings,
        RowIntervalTitle,
        RowIntervalSubtitle,
        UnitMinutes,
        RowRetentionTitle,
        RowRetentionSubtitle,
        UnitDays,
        RowStartupTitle,
        RowStartupSubtitle,
        RowTrayTitle,
        RowTraySubtitle,
        RowBlockTitle,
        RowBlockSubtitle,
        RowLanguageTitle,
        RowLanguageSubtitle,
        LanguageAuto,
        LanguageEnglish,
        LanguageChinese,

        SectionStorage,
        StorageNote,
        FooterFiles,

        PreviewTitle,
        RecoveryTitle,
        RecoveryNotice,
        PaneRecords,
        PaneWindows,
        PaneDetails,
        ItemFullDesktop,
        ItemFullDesktopHint,
        NoScreenshot,
        NoRecords,
        SummaryWindows,
        SummaryTabs,

        FieldCapturedAt,
        FieldWindows,
        FieldScreenshots,
        FieldTabs,
        FieldDirectory,
        FieldTitle,
        FieldProcess,
        FieldCommandLine,
        FieldWindowClass,
        FieldGeometry,
        FieldScreenshotStatus,
        GeometryAt,
        ValueUnknown,
        ValueNoTitle,
        ValueUnreadable,
        ValueUnnamed,
        ValuePathUnreadable,
        ValueMinimized,
        ValueUnknownProcess,

        TrayShow,
        TrayCaptureNow,
        TrayExit,
        TrayStillRecording,
        TrayStillRecordingText,

        ShutdownBlockReason,
        CaptureFailedPrefix,

        Count
    };

    void SetLanguage(Language preference);
    Language CurrentLanguagePreference();
    bool UsingChinese();

    /// 取词条。返回的指针指向静态存储，切换语言后需要重新取。
    const wchar_t* S(Str id);

    /// 词条内含一个 %d / %llu / %s 占位符时使用。
    std::wstring Format(Str id, int value);
    std::wstring Format(Str id, const std::wstring& value);
    std::wstring FormatCountdown(unsigned long long minutes, unsigned long long seconds);
}
