using System.Runtime.InteropServices;
using System.Windows.Automation;

namespace WindowChronicle;

internal static class ExplorerTabReader
{
    private sealed class ShellLocation
    {
        internal string DisplayName { get; init; } = "";
        internal string Location { get; init; } = "";
        internal string Kind { get; init; } = "";
    }

    internal static List<ExplorerTabRecord> Read(nint explorerWindow)
    {
        List<ShellLocation> shellLocations = ReadShellLocations(explorerWindow);
        List<ExplorerTabRecord> tabs = ReadAutomationTabs(explorerWindow);

        if (tabs.Count == 0)
        {
            for (int i = 0; i < shellLocations.Count; i++)
            {
                ShellLocation shell = shellLocations[i];
                tabs.Add(new ExplorerTabRecord
                {
                    Index = i + 1,
                    DisplayName = shell.DisplayName,
                    Location = shell.Location,
                    LocationKind = shell.Kind
                });
            }
            return tabs;
        }

        if (tabs.Count == shellLocations.Count)
        {
            for (int i = 0; i < tabs.Count; i++)
                Merge(tabs[i], shellLocations[i]);
            return tabs;
        }

        bool[] used = new bool[shellLocations.Count];
        foreach (ExplorerTabRecord tab in tabs)
        {
            int match = FindBestMatch(tab, shellLocations, used);
            if (match < 0)
                continue;
            Merge(tab, shellLocations[match]);
            used[match] = true;
        }
        return tabs;
    }

    private static List<ExplorerTabRecord> ReadAutomationTabs(nint explorerWindow)
    {
        List<ExplorerTabRecord> result = new();
        try
        {
            AutomationElement root = AutomationElement.FromHandle(explorerWindow);
            Condition tabListCondition = new PropertyCondition(
                AutomationElement.AutomationIdProperty, "TabListView");
            AutomationElement? tabList = root.FindFirst(TreeScope.Descendants, tabListCondition);
            if (tabList is null)
                return result;

            Condition tabItemCondition = new PropertyCondition(
                AutomationElement.ControlTypeProperty, ControlType.TabItem);
            AutomationElementCollection items = tabList.FindAll(TreeScope.Children, tabItemCondition);
            for (int i = 0; i < items.Count; i++)
            {
                AutomationElement item = items[i];
                bool selected = false;
                if (item.TryGetCurrentPattern(SelectionItemPattern.Pattern, out object pattern))
                {
                    try { selected = ((SelectionItemPattern)pattern).Current.IsSelected; }
                    catch (ElementNotAvailableException) { }
                }

                string name = SafeCurrentName(item);
                result.Add(new ExplorerTabRecord
                {
                    Index = i + 1,
                    DisplayName = name,
                    Location = name,
                    LocationKind = LooksLikeFileSystemPath(name) ? "filesystem" : "uia-display-name",
                    IsSelected = selected
                });
            }
        }
        catch (Exception ex)
        {
            Log.Write("读取资源管理器 Tab 的 UI Automation 信息失败: " + ex.Message);
        }
        return result;
    }

    private static List<ShellLocation> ReadShellLocations(nint explorerWindow)
    {
        List<ShellLocation> result = new();
        object? shellObject = null;
        object? windowsObject = null;
        try
        {
            Type? shellType = Type.GetTypeFromProgID("Shell.Application");
            if (shellType is null)
                return result;

            shellObject = Activator.CreateInstance(shellType);
            dynamic shell = shellObject!;
            windowsObject = shell.Windows();
            dynamic windows = windowsObject;
            int count = Convert.ToInt32(windows.Count);
            for (int i = 0; i < count; i++)
            {
                object? itemObject = null;
                try
                {
                    itemObject = windows.Item(i);
                    if (itemObject is null)
                        continue;
                    dynamic item = itemObject;
                    long hwndValue = Convert.ToInt64(item.HWND);
                    if (new nint(hwndValue) != explorerWindow)
                        continue;

                    string displayName = SafeToString(item.LocationName);
                    string locationUrl = SafeToString(item.LocationURL);
                    string location;
                    string kind;
                    if (locationUrl.StartsWith("file:", StringComparison.OrdinalIgnoreCase))
                    {
                        location = Uri.TryCreate(locationUrl, UriKind.Absolute, out Uri? uri)
                            ? uri.LocalPath
                            : locationUrl;
                        kind = "filesystem";
                    }
                    else if (!string.IsNullOrWhiteSpace(locationUrl))
                    {
                        location = locationUrl;
                        kind = "uri";
                    }
                    else
                    {
                        location = displayName;
                        kind = "shell-location";
                    }

                    result.Add(new ShellLocation
                    {
                        DisplayName = displayName,
                        Location = location,
                        Kind = kind
                    });
                }
                catch (Exception ex)
                {
                    Log.Write("读取一个 Shell Tab 失败: " + ex.Message);
                }
                finally
                {
                    ReleaseComObject(itemObject);
                }
            }
        }
        catch (Exception ex)
        {
            Log.Write("读取 Shell.Windows 失败: " + ex.Message);
        }
        finally
        {
            ReleaseComObject(windowsObject);
            ReleaseComObject(shellObject);
        }
        return result;
    }

    private static int FindBestMatch(ExplorerTabRecord tab, List<ShellLocation> locations, bool[] used)
    {
        for (int i = 0; i < locations.Count; i++)
        {
            if (!used[i] && string.Equals(tab.Location, locations[i].Location, StringComparison.OrdinalIgnoreCase))
                return i;
        }
        for (int i = 0; i < locations.Count; i++)
        {
            if (!used[i] && string.Equals(tab.DisplayName, locations[i].DisplayName, StringComparison.OrdinalIgnoreCase))
                return i;
        }
        return -1;
    }

    private static void Merge(ExplorerTabRecord tab, ShellLocation location)
    {
        if (!string.IsNullOrWhiteSpace(location.DisplayName))
            tab.DisplayName = location.DisplayName;
        if (!string.IsNullOrWhiteSpace(location.Location))
            tab.Location = location.Location;
        tab.LocationKind = location.Kind;
    }

    private static string SafeCurrentName(AutomationElement element)
    {
        try { return element.Current.Name ?? string.Empty; }
        catch (ElementNotAvailableException) { return string.Empty; }
    }

    private static string SafeToString(object? value) => value is null ? string.Empty : Convert.ToString(value) ?? string.Empty;

    private static bool LooksLikeFileSystemPath(string value) =>
        !string.IsNullOrWhiteSpace(value) &&
        (value.StartsWith("\\\\", StringComparison.Ordinal) ||
         (value.Length >= 3 && char.IsLetter(value[0]) && value[1] == ':' && (value[2] == '\\' || value[2] == '/')));

    private static void ReleaseComObject(object? value)
    {
        if (value is null || !Marshal.IsComObject(value))
            return;
        try { Marshal.FinalReleaseComObject(value); }
        catch { }
    }
}
