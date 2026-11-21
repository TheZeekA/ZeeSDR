// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using System.Globalization;
using System.Runtime.InteropServices;
using Microsoft.UI;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Windows.ApplicationModel.DataTransfer;
using Windows.UI;
using ZeeSDR.App.Composition;
using ZeeSDR.Native.Interop;
using ZeeSDR.Shell;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.App.Views;

/// <summary>
/// The About dialog (palette action "About ZeeSDR", 5a P14). The licence notices and the source notice open only from
/// the app's own folder, by fixed name, and only when they are regular files (not links), with their Windows app
/// (ShellExecute, verb open). UI thread only.
/// </summary>
public sealed partial class AboutDialog : ContentDialog
{
    /// <summary>The third-party licence notices beside ZeeSDR.exe (written by package.ps1).</summary>
    public const string NoticesFile = "THIRD-PARTY-NOTICES.txt";

    /// <summary>The GPL source offer beside ZeeSDR.exe (written by package.ps1).</summary>
    public const string SourceFile = "SOURCE.txt";

    /// <summary>The folder with the bundled source zips and README-SOURCE.txt (package.ps1; the installer puts it in the app folder).</summary>
    public const string SourceFolder = "source";

    private readonly ShellComposition c;
    private readonly HelpPack help;

    public AboutDialog(ShellComposition composition)
    {
        c = composition ?? throw new ArgumentNullException(nameof(composition));
        help = c.HelpPack;
        InitializeComponent();
        AutomationProperties.SetName(this, help.Text(HelpKeys.AboutTitle));
        CloseButtonText = help.Text(HelpKeys.AboutClose);
        VersionText.Text = VersionLine(help, ShellComposition.Version);
        AuthorText.Text = help.Text(HelpKeys.AboutAuthor);
        EmailLink.Content = AboutDetails.ContactEmail;
        EmailLink.NavigateUri = new Uri("mailto:" + AboutDetails.ContactEmail);
        AutomationProperties.SetName(EmailLink, AboutDetails.ContactEmail);
        ProjectLink.Content = help.Text(HelpKeys.AboutProjectLink);
        AutomationProperties.SetName(ProjectLink, help.Text(HelpKeys.AboutProjectLink));
        LicenceTitle.Text = help.Text(HelpKeys.AboutLicenceTitle);
        LicenceBody.Text = help.Text(HelpKeys.AboutLicenceBody);
        LicenceLink.Content = help.Text(HelpKeys.AboutLicenceLink);
        CreditTitle.Text = help.Text(HelpKeys.AboutCreditTitle);
        CreditBody.Text = help.Text(HelpKeys.AboutCreditBody);
        CreditLink.Content = help.Text(HelpKeys.AboutCreditLink);
        AutomationProperties.SetName(CreditLink, help.Text(HelpKeys.AboutCreditLink));
        AutomationProperties.SetName(CreditTitle, CreditTitle.Text);
        Setup(LicencesButton, HelpKeys.AboutLicences, HelpKeys.AboutLicencesMissing, NoticesFile);
        Setup(SourceButton, HelpKeys.AboutSource, HelpKeys.AboutSourceMissing, SourceFile);
        Setup(LogFolderButton, HelpKeys.AboutLogFolder, null, null);
        Setup(CopyButton, HelpKeys.AboutCopyDetails, null, null);
        AbiText.Text = help.Text(HelpKeys.AboutAbi).Replace("{engine}", Abi(NativeVersions.EngineAbi), StringComparison.Ordinal)
            .Replace("{renderer}", Abi(NativeVersions.RendererAbi), StringComparison.Ordinal);
        ActualThemeChanged += (_, _) => ApplyWordmarkTheme();
        Loaded += (_, _) => ApplyWordmarkTheme();
        ApplyWordmarkTheme();
    }

    /// <summary>"Version 0.5.0 (build 1a2b3c4d5e6f)", or "(development build)" without a commit.</summary>
    public static string VersionLine(HelpPack help, AppVersion v)
    {
        ArgumentNullException.ThrowIfNull(help);
        ArgumentNullException.ThrowIfNull(v);
        return v.Commit is { } commit
            ? help.Text(HelpKeys.AboutVersion).Replace("{version}", v.SemVer, StringComparison.Ordinal).Replace("{commit}", commit, StringComparison.Ordinal)
            : help.Text(HelpKeys.AboutVersionDev).Replace("{version}", v.SemVer, StringComparison.Ordinal);
    }

    /// <summary>The app's version without the build metadata after <c>+</c> (the self-test and older callers).</summary>
    public static string Version() => ShellComposition.Version.SemVer;

    /// <summary>The details "Copy details" puts on the clipboard (invariant; never a path with the user name).</summary>
    public string Details() => AboutDetails.Text(ShellComposition.Version, Abi(NativeVersions.EngineAbi), Abi(NativeVersions.RendererAbi),
        Environment.OSVersion.Version, RuntimeInformation.ProcessArchitecture.ToString(), CultureInfo.CurrentUICulture, CultureInfo.CurrentCulture,
        c.IsSelfTest, c.HasCustomConfigRoot);

    /// <summary>A file ZeeSDR ships beside its exe, if it is there and a regular file (never a link).</summary>
    internal static string? ShippedFile(string name)
    {
        string path = Path.Combine(AppContext.BaseDirectory, name);
        try
        {
            return File.Exists(path) && (File.GetAttributes(path) & FileAttributes.ReparsePoint) == 0 ? path : null;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            return null;
        }
    }

    /// <summary>A folder ZeeSDR ships beside its exe, if it is there and a real folder (never a link).</summary>
    internal static string? ShippedFolder(string name)
    {
        string path = Path.Combine(AppContext.BaseDirectory, name);
        try
        {
            return Directory.Exists(path) && (File.GetAttributes(path) & FileAttributes.ReparsePoint) == 0 ? path : null;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            return null;
        }
    }

    private void Setup(Button b, string labelKey, string? missingKey, string? file)
    {
        string label = help.Text(labelKey);
        b.Content = label;
        AutomationProperties.SetName(b, label);
        if (file is not null && ShippedFile(file) is null)
        {
            b.IsEnabled = false;
            string why = help.Text(missingKey!);
            ToolTipService.SetToolTip(b, why);
            AutomationProperties.SetHelpText(b, why);
        }
    }

    private void OnLicences(object sender, RoutedEventArgs e) => OpenShipped(NoticesFile);

    // The bundled source folder (both source zips and README-SOURCE.txt) when it is there, else the source notice.
    private void OnSource(object sender, RoutedEventArgs e)
    {
        if (ShippedFolder(SourceFolder) is { } folder)
        {
            Launch(folder, SourceFolder);
            return;
        }

        OpenShipped(SourceFile);
    }

    private void OnLogFolder(object sender, RoutedEventArgs e) => c.OpenLogFolder();

    private void OnCopy(object sender, RoutedEventArgs e)
    {
        try
        {
            var data = new DataPackage();
            data.SetText(Details());
            Clipboard.SetContent(data);
            CopiedText.Text = help.Text(HelpKeys.AboutCopied);
            CopiedText.Visibility = Visibility.Visible;
        }
        catch (COMException ex)
        {
            c.Log.Warn("about: copying the details failed: " + ex.Message); // the clipboard is busy
        }
    }

    private void OpenShipped(string name)
    {
        if (ShippedFile(name) is not { } path)
        {
            c.Log.Warn($"about: {name} isn't beside ZeeSDR.exe");
            return;
        }

        Launch(path, name);
    }

    private void Launch(string path, string name)
    {
        try
        {
            Process.Start(new ProcessStartInfo(path) { UseShellExecute = true, Verb = "open" })?.Dispose();
        }
#pragma warning disable CA1031 // A failed launch (no app for .txt) is logged, never a crash.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            c.Log.Warn($"about: opening {name} failed: {ex.Message}");
        }
    }

    /// <summary>An ABI version, or "unknown" (exempt from the engine worker: these two calls take no lock).</summary>
    private static string Abi(Func<uint> read)
    {
        try
        {
            return read().ToString(CultureInfo.InvariantCulture);
        }
        catch (Exception e) when (e is DllNotFoundException or EntryPointNotFoundException or BadImageFormatException)
        {
            return "unknown";
        }
    }

    /// <summary>The wordmark as the brand files draw it: on Night with warm white in dark, on white with Night in light.</summary>
    private void ApplyWordmarkTheme()
    {
        if (Services.ContrastWatcher.SystemHighContrast)
        {
            // The system colours, never the brand ones (5a P8): the text colour on the window colour.
            HcColors sys = Services.ContrastWatcher.SystemColors();
            Wordmark.Background = new SolidColorBrush(Services.ContrastWatcher.ToColor(sys.Window));
            var text = new SolidColorBrush(Services.ContrastWatcher.ToColor(sys.WindowText));
            Zee.Foreground = text;
            Sdr.Foreground = text;
            Tagline.Foreground = text;
            return;
        }

        bool light = ActualTheme == ElementTheme.Light;
        var night = (Color)Application.Current.Resources["ZsNight"];
        var warm = (Color)Application.Current.Resources["ZsWarmWhite"];
        Wordmark.Background = new SolidColorBrush(light ? Colors.White : night);
        Zee.Foreground = new SolidColorBrush(light ? night : warm);
        Tagline.Foreground = new SolidColorBrush(light ? Color.FromArgb(0xFF, 0x47, 0x55, 0x69) : Color.FromArgb(0xFF, 0x94, 0xA3, 0xB8));
    }
}
