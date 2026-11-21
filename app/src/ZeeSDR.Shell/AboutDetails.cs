// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text;

namespace ZeeSDR.Shell;

/// <summary>
/// The About box's "Copy details" (5a P14): invariant English text for a bug report (the version and commit, the engine
/// and renderer ABI, Windows, the architecture, the UI language and culture, whether this is the self-test). It never
/// holds a path with the user name: the log folder is written as <c>%LOCALAPPDATA%\ZeeSDR\logs</c>.
/// </summary>
public static class AboutDetails
{
    /// <summary>Who made ZeeSDR (also in the About box and its Copy details).</summary>
    public const string Author = "Teddy Jones";

    /// <summary>The address for questions and bug reports.</summary>
    public const string ContactEmail = "teddyjones@outlook.co.nz";

    /// <summary>The ZeeSDR project page (private until the repository is made public).</summary>
    public const string ProjectUrl = "https://github.com/TheZeekA/ZeeSDR";

    /// <summary>The credit to SDR++ (also in the About box, the notices and README-SOURCE.txt).</summary>
    public const string SdrppCredit = "ZeeSDR is built on SDR++ by Alexandre Rouma (AlexandreRouma) and its contributors.";

    /// <summary>SDR++ on GitHub.</summary>
    public const string SdrppUrl = "https://github.com/AlexandreRouma/SDRPlusPlus";

    public static string Text(AppVersion version, string engineAbi, string rendererAbi, Version windows, string architecture,
        CultureInfo uiLanguage, CultureInfo culture, bool selfTest, bool customConfigRoot)
    {
        ArgumentNullException.ThrowIfNull(version);
        ArgumentNullException.ThrowIfNull(windows);
        ArgumentNullException.ThrowIfNull(uiLanguage);
        ArgumentNullException.ThrowIfNull(culture);
        var sb = new StringBuilder();
        CultureInfo inv = CultureInfo.InvariantCulture;
        sb.Append(inv, $"ZeeSDR {version.SemVer} ({(version.Commit is { } c ? "build " + c : "development build")})").AppendLine();
        sb.Append(inv, $"Developed by {Author}, {ContactEmail}").AppendLine();
        sb.Append(inv, $"ZeeSDR on GitHub: {ProjectUrl}").AppendLine();
        sb.Append(inv, $"{SdrppCredit} {SdrppUrl}").AppendLine();
        sb.Append(inv, $"Engine ABI {engineAbi}").AppendLine();
        sb.Append(inv, $"Renderer ABI {rendererAbi}").AppendLine();
        sb.Append(inv, $"Windows {windows.Major}.{windows.Minor}.{windows.Build}").AppendLine();
        sb.Append(inv, $"Architecture {architecture}").AppendLine();
        sb.Append(inv, $"UI language {Name(uiLanguage)}, culture {Name(culture)}").AppendLine();
        sb.Append(inv, $"Self-test: {(selfTest ? "yes" : "no")}").AppendLine();
        sb.Append(customConfigRoot ? @"Log folder: <--config-root>\logs" : @"Log folder: %LOCALAPPDATA%\ZeeSDR\logs").AppendLine();
        return sb.ToString();
    }

    private static string Name(CultureInfo c) => c.Name.Length == 0 ? "invariant" : c.Name;
}
