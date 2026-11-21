// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Storage;

/// <summary>Where the shell keeps its files (§5.3). The root is <c>%APPDATA%\ZeeSDR</c> or the <c>--config-root</c> directory.</summary>
public sealed class AppPaths
{
    /// <summary>Uses <paramref name="root"/> for everything, including logs (<c>root\logs</c>).</summary>
    public AppPaths(string root)
        : this(root, null)
    {
    }

    private AppPaths(string root, string? logsDir)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(root);
        Root = root;
        LogsDir = logsDir ?? Path.Combine(root, "logs");
    }

    public string Root { get; }

    /// <summary>The engine's config directory (<c>root\engine</c>).</summary>
    public string EngineConfigDir => Path.Combine(Root, "engine");

    public string ShellJson => Path.Combine(Root, "shell.json");

    public string BookmarksJson => Path.Combine(Root, "bookmarks.json");

    public string PalettesDir => Path.Combine(Root, "palettes");

    public string BandPlansDir => Path.Combine(Root, "bandplans");

    /// <summary>The user's own presets (<c>root\presets</c>). The shipped ones are in <c>&lt;exe&gt;\presets</c>.</summary>
    public string PresetsDir => Path.Combine(Root, "presets");

    /// <summary><c>%LOCALAPPDATA%\ZeeSDR\logs</c>, or <c>root\logs</c> when the root came from <c>--config-root</c>.</summary>
    public string LogsDir { get; }

    /// <summary>The normal locations: <c>%APPDATA%\ZeeSDR</c> and <c>%LOCALAPPDATA%\ZeeSDR\logs</c>.</summary>
    public static AppPaths Default()
    {
        string roaming = Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);
        string local = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        return new AppPaths(Path.Combine(roaming, "ZeeSDR"), Path.Combine(local, "ZeeSDR", "logs"));
    }

    /// <summary>
    /// <see cref="Default"/> when <paramref name="configRoot"/> is empty, otherwise that directory (made absolute) with logs
    /// beside it. Throws <see cref="ArgumentException"/> for a path that is not valid, so the caller can report it.
    /// </summary>
    public static AppPaths FromCommandLine(string? configRoot) =>
        string.IsNullOrWhiteSpace(configRoot) ? Default() : new AppPaths(Path.GetFullPath(configRoot));
}
