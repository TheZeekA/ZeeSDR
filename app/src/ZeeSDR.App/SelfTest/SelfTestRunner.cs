// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text;
using Microsoft.UI.Windowing;
using Windows.Graphics;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using ZeeSDR.App.Composition;
using ZeeSDR.App.Controls;
using ZeeSDR.App.Services;
using ZeeSDR.App.Views;
using ZeeSDR.Native.Interop;
using ZeeSDR.Native.Render;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Signals;
using ZeeSDR.Shell.Text;
using ZeeSDR.Shell.Waterfall;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.SelfTest;

/// <summary>
/// The in-process scenario runner (P18, <c>--self-test &lt;seconds&gt;</c>). It runs on the UI thread after startup and
/// drives the real view-models. Each step has its own timeout and writes <c>PASS &lt;step&gt;</c> or
/// <c>FAIL &lt;step&gt;: &lt;reason&gt;</c> to <c>--self-test-out</c>, then a final <c>self-test: PASS|FAIL</c>.
/// Exit codes: 0 PASS, 1 FAIL, 2 its own deadline passed (the process is terminated), 3 the engine did not stop (the
/// composition terminates the process).
/// </summary>
public sealed class SelfTestRunner
{
    public const int ExitPass = 0;
    public const int ExitFail = 1;
    public const int ExitDeadline = 2;

    private static readonly TimeSpan Poll = TimeSpan.FromMilliseconds(50);

    /// <summary>The shutdown step's bound: up to 10 s of settings flush plus the 20 s engine stop, with room to spare.</summary>
    private static readonly TimeSpan ShutdownStepTimeout = TimeSpan.FromSeconds(40);
    /// <summary>The steps a <c>--self-test-steps</c> run keeps: the start and the orderly end.</summary>
    private static readonly string[] AlwaysSteps = ["startup", "waterfall-attached", "startup-error-page", "shutdown", "finalizers", "close-with-pending-tip"];
    private static readonly string[] RequiredSources = ["File", "RTL-SDR"];
    private static readonly UTF8Encoding Utf8 = new(false);

    private readonly ShellComposition c;
    private readonly CommandLine cl;
    private readonly object gate = new();
    private bool failed;
    private bool finished;

    public SelfTestRunner(ShellComposition c, CommandLine cl)
    {
        this.c = c ?? throw new ArgumentNullException(nameof(c));
        this.cl = cl ?? throw new ArgumentNullException(nameof(cl));
    }

    private MainViewModel Main => c.Main;

    /// <summary>Runs every step and returns the exit code (0 or 1). The deadline ends the process with code 2.</summary>
    public async Task<int> RunAsync()
    {
        if (cl.SelfTestOut is { } path)
        {
            try
            {
                File.WriteAllText(path, "", Utf8);
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException)
            {
                c.Log.Error("self-test: can't write " + path + ": " + e.Message);
            }
        }

        using var deadline = new Timer(_ => OnDeadline(), null, TimeSpan.FromSeconds(cl.SelfTestSeconds), Timeout.InfiniteTimeSpan);
        StartupResult r = await c.Startup.ConfigureAwait(true);
        if (r.Ok)
        {
            await Step("startup", TimeSpan.FromSeconds(1), () => Task.FromResult<string?>(null)).ConfigureAwait(true);
            StartLook look = RecordLook();
            await Step("waterfall-attached", TimeSpan.FromSeconds(11), AttachedAsync).ConfigureAwait(true);
            WriteDisplayInfo();
            await Step("sources", TimeSpan.FromSeconds(5), SourcesAsync).ConfigureAwait(true);
            await Step("settings-untouched", TimeSpan.FromSeconds(40), SettingsUntouchedAsync).ConfigureAwait(true);
            await Step("preset-picker", TimeSpan.FromSeconds(30), PresetPickerAsync).ConfigureAwait(true);
            await Step("start", TimeSpan.FromSeconds(10), StartAsync).ConfigureAwait(true);
            await Step("tune", TimeSpan.FromSeconds(5), TuneAsync).ConfigureAwait(true);
            await Step("mode-picker", TimeSpan.FromSeconds(8), ModePickerAsync).ConfigureAwait(true);
            await Step("palette", TimeSpan.FromSeconds(6), PaletteAsync).ConfigureAwait(true);
            await Step("palette-search", TimeSpan.FromSeconds(3), PaletteSearchAsync).ConfigureAwait(true);
            await Step("tier", TimeSpan.FromSeconds(10), TierAsync).ConfigureAwait(true);
            await Step("waterfall-frames", TimeSpan.FromSeconds(11), FramesAsync).ConfigureAwait(true);
            await Step("waterfall-resize", TimeSpan.FromSeconds(12), ResizeAsync).ConfigureAwait(true);
            await Step("waterfall-minimise", TimeSpan.FromSeconds(10), MinimiseAsync).ConfigureAwait(true);
            await Step("waterfall-snapshot", TimeSpan.FromSeconds(10), SnapshotAsync).ConfigureAwait(true);
            await Step("settings-render", TimeSpan.FromSeconds(12), SettingsRenderAsync).ConfigureAwait(true);
            await Step("settings-controls", TimeSpan.FromSeconds(8), SettingsControlsAsync).ConfigureAwait(true);
            await Step("help-flyout", TimeSpan.FromSeconds(60), HelpFlyoutAsync).ConfigureAwait(true);
            await Step("tooltip-text", TimeSpan.FromSeconds(5), TooltipTextAsync).ConfigureAwait(true);
            await Step("settings-reorder", TimeSpan.FromSeconds(5), SettingsReorderAsync).ConfigureAwait(true);
            await Step("frequency-box", TimeSpan.FromSeconds(8), FrequencyBoxAsync).ConfigureAwait(true);
            await Step("bookmark", TimeSpan.FromSeconds(5), BookmarkAsync).ConfigureAwait(true);
            await Step("signals-find", TimeSpan.FromSeconds(30), SignalsFindAsync).ConfigureAwait(true);
            await Step("toolbar-narrow", TimeSpan.FromSeconds(15), ToolbarNarrowAsync).ConfigureAwait(true);
            await Step("title-bar-regions", TimeSpan.FromSeconds(80), TitleBarRegionsAsync).ConfigureAwait(true);

            // Steps that change state come after every step that assumes the 1c defaults, and put back what they changed (R39).
            await Step("preset-apply", TimeSpan.FromSeconds(90), PresetApplyAsync).ConfigureAwait(true);
            await Step("bookmarks-import", TimeSpan.FromSeconds(15), BookmarksImportAsync).ConfigureAwait(true);
            await Step("station-label", TimeSpan.FromSeconds(10), StationLabelAsync).ConfigureAwait(true);
            await Step("find-stations-cancel", TimeSpan.FromSeconds(20), FindStationsCancelAsync).ConfigureAwait(true);
            await Step("record-audio", TimeSpan.FromSeconds(30), RecordAudioAsync).ConfigureAwait(true);
            await Step("rigctl-loopback", TimeSpan.FromSeconds(30), RigctlLoopbackAsync).ConfigureAwait(true);
            if (cl.SelfTestImport is { } folder)
            {
                await Step("import", TimeSpan.FromSeconds(60), () => ImportAsync(folder)).ConfigureAwait(true);
                await Step("palette-persist", TimeSpan.FromSeconds(10), PalettePersistAsync).ConfigureAwait(true);
            }

            await Step("tips", TimeSpan.FromSeconds(60), TipsAsync).ConfigureAwait(true);
            await Step("tip-fallback", TimeSpan.FromSeconds(60), TipFallbackAsync).ConfigureAwait(true);
            await Step("coach", TimeSpan.FromSeconds(30), CoachAsync).ConfigureAwait(true);
            // After the coaching checks: it plays another recording (and puts the first one back).
            await Step("pager-decode", TimeSpan.FromSeconds(40), PagerDecodeAsync).ConfigureAwait(true);
            await Step("decoders-off-cost", TimeSpan.FromSeconds(10), DecodersOffCostAsync).ConfigureAwait(true);
            await Step("receivers", TimeSpan.FromSeconds(30), ReceiversAsync).ConfigureAwait(true);
            await Step("dialog-gate", TimeSpan.FromSeconds(60), DialogGateAsync).ConfigureAwait(true);
            await Step("wizard", TimeSpan.FromSeconds(120), WizardAsync).ConfigureAwait(true);
            await Step("driver-dialog", TimeSpan.FromSeconds(60), DriverDialogAsync).ConfigureAwait(true);
            await Step("rtl-tcp", TimeSpan.FromSeconds(120), RtlTcpAsync).ConfigureAwait(true);
            await Step("rtl-tcp-refused", TimeSpan.FromSeconds(120), RtlTcpRefusedAsync).ConfigureAwait(true);

            // The accessibility steps change the window and the tier, and put them back; they need nothing the steps above leave.
            if (Wanted("layout-audit", Services.TextScale.Factor > 1 || cl.UiLanguage == "qps-ploc"))
            {
                await Step("layout-audit", TimeSpan.FromSeconds(40), LayoutAuditAsync).ConfigureAwait(true);
            }

            if (Wanted("a11y-audit", true))
            {
                await Step("a11y-audit", TimeSpan.FromSeconds(60), A11yAuditAsync).ConfigureAwait(true);
            }

            if (Wanted("pseudo-audit", cl.UiLanguage == "qps-ploc"))
            {
                await Step("pseudo-audit", TimeSpan.FromSeconds(60), PseudoAuditAsync).ConfigureAwait(true);
            }

            if (Wanted("high-contrast", cl.HighContrastTest))
            {
                await Step("high-contrast", TimeSpan.FromSeconds(15), HighContrastAsync).ConfigureAwait(true);
            }

            // Last: a recording left running into the close path (the shutdown finalises it; SelfTestTests reads the file).
            await Step("record-close", TimeSpan.FromSeconds(30), RecordCloseAsync).ConfigureAwait(true);
            if (cl.Screenshot is { } shot)
            {
                await Step("screenshot", TimeSpan.FromSeconds(60), () => ScreenshotAsync(shot, look)).ConfigureAwait(true);
            }

            // After the screenshot (review I-4): the pager is never on while a screenshot is taken.
            await Step("decoders-close", TimeSpan.FromSeconds(30), DecodersCloseAsync).ConfigureAwait(true);
        }
        else
        {
            Write($"INFO startup failed: {r.Title}: {OneLine(r.Message)}");
            await Step("startup-error-page", TimeSpan.FromSeconds(10), ErrorPageAsync).ConfigureAwait(true);
        }

        if (r.Ok)
        {
            // The wizard left open on its radio page through the shutdown and the close: its 2 s re-probe and its queued
            // focus work are due as the window goes, and must leave it alone (the exit code is the proof).
            await Step("wizard-open-at-close", TimeSpan.FromSeconds(30), WizardOpenAtCloseAsync).ConfigureAwait(true);
        }

        await Step("shutdown", ShutdownStepTimeout, ShutdownAsync).ConfigureAwait(true);
        // Owner crash (0.2.0-beta.5, 0xC0000409 at exit): anything WinRT that a collection would release on the finalizer
        // thread (the single-instance key's AppInstance, whose mutex only its own thread may release) goes now, while the
        // self-test still watches; a fail-fast here ends the process with a non-zero code.
        await Step("finalizers", TimeSpan.FromSeconds(30), () =>
        {
            GC.Collect();
            GC.WaitForPendingFinalizers();
            GC.Collect();
            return Task.FromResult<string?>(null);
        }).ConfigureAwait(true);
        QueueUiWorkForClose();
        if (r.Ok)
        {
            await Step("close-with-pending-tip", TimeSpan.FromSeconds(5), CloseWithPendingTip).ConfigureAwait(true);
        }

        lock (gate)
        {
            if (finished)
            {
                return ExitDeadline; // the deadline wrote the result (and is terminating the process)
            }

            WriteLocked(failed ? "self-test: FAIL" : "self-test: PASS");
            finished = true;
            return failed ? ExitFail : ExitPass;
        }
    }

    private static string OneLine(string s) => s.ReplaceLineEndings(" | ");

    private int ShownRows() =>
        c.Panel.Sections.Where(s => s.IsShown).SelectMany(s => s.Groups).SelectMany(g => g.Settings).Count(r => r.IsShown);

    /// <summary>Polls <paramref name="cond"/> on the UI thread until it holds or <paramref name="timeout"/> passes.</summary>
    private static async Task<bool> WaitFor(Func<bool> cond, TimeSpan timeout)
    {
        DateTime end = DateTime.UtcNow + timeout;
        while (!cond())
        {
            if (DateTime.UtcNow >= end)
            {
                return false;
            }

            await Task.Delay(Poll).ConfigureAwait(true);
        }

        return true;
    }

    private async Task Step(string name, TimeSpan timeout, Func<Task<string?>> body)
    {
        if (cl.SelfTestSteps is { } only && !only.Contains(name) && !AlwaysSteps.Contains(name))
        {
            return; // not asked for (--self-test-steps)
        }

        string? problem;
        try
        {
            Task<string?> run = body();
            Task first = await Task.WhenAny(run, Task.Delay(timeout)).ConfigureAwait(true);
            problem = first == run ? await run.ConfigureAwait(true) : $"timed out after {timeout.TotalSeconds:0.#} s";
        }
#pragma warning disable CA1031 // A throwing step is a failed step.
        catch (Exception e)
#pragma warning restore CA1031
        {
            problem = $"{e.GetType().Name}: {e.Message}";
            c.Log.Error($"self-test step {name} threw: {e}"); // the stack, for the log only
        }

        lock (gate)
        {
            if (problem is null)
            {
                WriteLocked("PASS " + name);
            }
            else
            {
                failed = true;
                WriteLocked($"FAIL {name}: {OneLine(problem)}");
            }
        }
    }

    private Task<string?> SourcesAsync()
    {
        string[] missing = [.. RequiredSources.Where(s => !Main.Sources.Contains(s))];
        return Task.FromResult(missing.Length == 0 ? null : $"missing {string.Join(", ", missing)} (have {string.Join(", ", Main.Sources)})");
    }


    /// <summary>
    /// The steps the 5a accessibility pass adds. They run when asked for by name (<c>--self-test-steps</c>), and in a full
    /// run only when the switch they test is on (<c>--text-scale</c> above 1 or <c>qps-ploc</c> for the layout audit,
    /// <c>--high-contrast-test</c> for the high-contrast one), so a plain self-test is unchanged.
    /// </summary>
    private bool Wanted(string name, bool switchedOn) => cl.SelfTestSteps is { } list ? list.Contains(name) : switchedOn;

    /// <summary>
    /// Layout audit: every section open in Advanced, then <see cref="LayoutAudit"/> over the main window, at the window's
    /// size and again at the narrowest. Puts the tier and the open sections back.
    /// </summary>
    private async Task<string?> LayoutAuditAsync()
    {
        if (c.Window is not MainWindow w)
        {
            return "no main window";
        }

        if (w.AppWindow.Presenter is OverlappedPresenter { State: OverlappedPresenterState.Maximized } max)
        {
            max.Restore();
        }

        Tier tier = Main.Tier;
        (SectionViewModel Section, bool Open)[] open = [.. c.Panel.Sections.Select(s => (s, s.IsExpanded))];
        SizeInt32 before = w.AppWindow.Size;
        double scale = w.Content?.XamlRoot?.RasterizationScale ?? 1;
        try
        {
            await Main.SetTierAsync(Tier.Advanced).ConfigureAwait(true);
            foreach (SectionViewModel s in c.Panel.Sections.Where(s => s.IsShown))
            {
                s.IsExpanded = true;
            }

            var problems = new List<string>();
            foreach (double widthDip in new[] { before.Width / scale, Services.WindowPlacement.MinWidthDip })
            {
                w.AppWindow.Resize(new SizeInt32((int)Math.Ceiling(widthDip * scale), before.Height));
                await WaitFor(() => Math.Abs(w.AppWindow.Size.Width - (int)Math.Ceiling(widthDip * scale)) <= 2, TimeSpan.FromSeconds(3)).ConfigureAwait(true);
                await Task.Delay(700).ConfigureAwait(true); // two layout passes and the toolbar's refit
                foreach (string p in LayoutAudit.Run(w.AuditRoot))
                {
                    problems.Add($"at {widthDip:0} DIP: {p}");
                }

                if (w.ToolbarProblem() is { } t)
                {
                    problems.Add($"at {widthDip:0} DIP: toolbar: {t}");
                }
            }

            Write($"INFO layout-audit text scale {Services.TextScale.Factor:0.##} (body {Services.TextScale.Body:0.#} DIP, start button {((w.AuditRoot.FindName("StartButton") as Button)?.ActualHeight ?? 0):0.#} DIP high), language {cl.UiLanguage ?? "default"}, {problems.Count} problem(s)");
            return problems.Count == 0 ? null : string.Join(" | ", problems.Distinct().Take(12));
        }
        finally
        {
            w.AppWindow.Resize(before);
            foreach ((SectionViewModel s, bool o) in open)
            {
                s.IsExpanded = o;
            }

            await Main.SetTierAsync(tier).ConfigureAwait(true);
        }
    }

    /// <summary>
    /// A11y audit: every section open in Advanced, <see cref="A11yAudit"/> over the main window (and the decoder pane when
    /// it is open), then over the About box, the import dialog and the bookmark editor, each opened through the gate and
    /// closed again. Puts the tier and the open sections back.
    /// </summary>
    private Task<string?> A11yAuditAsync() => AuditEverythingAsync("a11y-audit", (root, xr) => A11yAudit.RunAll(root, xr));

    /// <summary>Pseudo audit (under <c>qps-ploc</c>): as the a11y audit, with <see cref="PseudoAudit"/>.</summary>
    private Task<string?> PseudoAuditAsync()
    {
        string file = Path.Combine(AppContext.BaseDirectory, "selftest", "pseudo-audit-allowlist.txt");
        if (!File.Exists(file))
        {
            return Task.FromResult<string?>("the allowlist is missing: " + file);
        }

        HashSet<string> allow = PseudoAudit.ParseAllowlist(File.ReadAllLines(file, Utf8));
        if (!c.HelpPack.IsPseudo)
        {
            return Task.FromResult<string?>("the help pack isn't the pseudo pack (run with --ui-language qps-ploc)");
        }

        return AuditEverythingAsync("pseudo-audit", (root, xr) => PseudoAudit.RunAll(root, xr, allow));
    }

    private async Task<string?> AuditEverythingAsync(string label, Func<UIElement?, XamlRoot, IReadOnlyList<string>> audit)
    {
        if (c.Window is not MainWindow w || w.Content?.XamlRoot is not { } xamlRoot)
        {
            return "no main window";
        }

        Tier tier = Main.Tier;
        (SectionViewModel Section, bool Open)[] open = [.. c.Panel.Sections.Select(s => (s, s.IsExpanded))];
        var problems = new List<string>();
        try
        {
            await Main.SetTierAsync(Tier.Advanced).ConfigureAwait(true);
            foreach (SectionViewModel s in c.Panel.Sections.Where(s => s.IsShown))
            {
                s.IsExpanded = true;
            }

            await Task.Delay(800).ConfigureAwait(true); // the rows realise and lay out
            problems.AddRange(audit(w.AuditRoot, xamlRoot).Select(p => "main window: " + p));
            await AuditDialogAsync(w, xamlRoot, "About", () => w.ShowAboutForTest() is not null, audit, problems).ConfigureAwait(true);
            await AuditDialogAsync(w, xamlRoot, "Import", () =>
            {
                _ = c.ShowImport?.Invoke();
                return c.ShowImport is not null;
            }, audit, problems).ConfigureAwait(true);
            await AuditDialogAsync(w, xamlRoot, "Bookmark editor", () =>
            {
                Main.Bookmarks.EditCommand.Execute(null);
                return true;
            }, audit, problems).ConfigureAwait(true);
        }
        finally
        {
            foreach ((SectionViewModel s, bool o) in open)
            {
                s.IsExpanded = o;
            }

            await Main.SetTierAsync(tier).ConfigureAwait(true);
        }

        Write($"INFO {label}: {problems.Count} problem(s)");
        foreach (string p in problems.Distinct().Take(300))
        {
            Write($"INFO {label} offender: {p}");
        }

        return problems.Count == 0 ? null : string.Join(" | ", problems.Distinct().Take(25));
    }

    private static async Task AuditDialogAsync(MainWindow w, XamlRoot root, string what, Func<bool> open, Func<UIElement?, XamlRoot, IReadOnlyList<string>> audit, List<string> problems)
    {
        if (!await WaitFor(() => !DialogGate.IsOpen, IoWait).ConfigureAwait(true) || !open())
        {
            problems.Add($"{what}: didn't open");
            return;
        }

        if (!await WaitFor(() => Dialogs(root) == 1, IoWait).ConfigureAwait(true))
        {
            problems.Add($"{what}: isn't showing");
            return;
        }

        await Task.Delay(500).ConfigureAwait(true);
        problems.AddRange(audit(null, root).Select(p => $"{what}: {p}"));
        foreach (Microsoft.UI.Xaml.Controls.Primitives.Popup p in Microsoft.UI.Xaml.Media.VisualTreeHelper.GetOpenPopupsForXamlRoot(root).ToArray())
        {
            (p.Child as ContentDialog)?.Hide();
        }

        if (!await WaitFor(() => !DialogGate.IsOpen && Dialogs(root) == 0, IoWait).ConfigureAwait(true))
        {
            problems.Add($"{what}: didn't close");
        }
    }

    /// <summary>
    /// High contrast: the renderer got the mapping (Grayscale, no glow, bloom, vignette, fill or persistence, the theme of
    /// the system's background), and the application's focus visuals are the high-visibility kind.
    /// </summary>
    private async Task<string?> HighContrastAsync()
    {
        HcColors? colors = Main.HighContrast;
        if (colors is null)
        {
            return "the high-contrast mapping is not on (no high contrast and no --high-contrast-test)";
        }

        int gray = c.Waterfall.PaletteNames.ToList().IndexOf("Grayscale");
        DisplaySettings? shown = null;
        bool ok = await WaitFor(() =>
        {
            shown = c.Renderer?.AppliedDisplayForTest;
            return shown is not null && shown.Palette == gray;
        }, TimeSpan.FromSeconds(8)).ConfigureAwait(true);
        if (shown is null)
        {
            return "the renderer has no display settings yet";
        }

        if (!ok)
        {
            return $"the renderer's palette is {shown.Palette}, not Grayscale ({gray})";
        }

        const uint Effects = 0x001 | 0x002 | 0x008 | 0x010 | 0x040; // glow, fill, persistence, bloom, vignette
        if ((shown.Features & Effects) != 0)
        {
            return $"effects are still on (features 0x{shown.Features:X})";
        }

        int theme = HighContrastDisplay.Luminance(colors.Window) >= 0.5 ? 1 : 0;
        if (shown.Theme != theme)
        {
            return $"the renderer's theme is {shown.Theme}, expected {theme}";
        }

        return Application.Current.FocusVisualKind == FocusVisualKind.HighVisibility
            ? null
            : $"focus visuals are {Application.Current.FocusVisualKind}, not HighVisibility";
    }

    private async Task<string?> StartAsync()
    {
        if (Main.RunState != RunState.Stopped)
        {
            return $"expected Stopped before start, was {Main.RunState}";
        }

        _ = Main.StartStopCommand.ExecuteAsync(null);
        return await WaitFor(() => Main.RunState == RunState.Running, TimeSpan.FromSeconds(10)).ConfigureAwait(true)
            ? null
            : $"run state is {Main.RunState}";
    }

    private async Task<string?> TuneAsync()
    {
        string before = Main.TunedText;
        double centre = Main.TunedHz - (Main.SelectedVfo?.OffsetHz ?? 0);
        EngineResult r = await Main.TuneAsync(centre + 200_000).ConfigureAwait(true);
        if (!r.Ok)
        {
            return $"tune refused: {r.Status} {r.Message}";
        }

        return await WaitFor(() => Main.TunedText != before, TimeSpan.FromSeconds(5)).ConfigureAwait(true)
            ? null
            : $"the frequency stayed {before}";
    }

    /// <summary>
    /// The toolbar mode picker (bound one way since the fix for sends on creation) still sends the user's choice: a
    /// different mode picked in the list reaches the engine, and picking the first one again restores it.
    /// </summary>
    private async Task<string?> ModePickerAsync()
    {
        if (c.Window is not MainWindow { ToolbarModePicker: { } picker })
        {
            return "the window has no mode picker";
        }

        if (Main.Mode is not { SelectedOption: { } first } mode || mode.Options.FirstOrDefault(o => !ReferenceEquals(o, first)) is not { } other)
        {
            return "no mode setting with two options";
        }

        foreach (OptionViewModel want in new[] { other, first })
        {
            picker.SelectedItem = want; // as the user's choice in the list
            string wanted = "\"" + want.Value + "\"";
            if (!await WaitFor(() => Main.Mode is { } m && m.EngineValue.GetRawText() == wanted && ReferenceEquals(picker.SelectedItem, m.SelectedOption), TimeSpan.FromSeconds(3))
                .ConfigureAwait(true))
            {
                return $"picked {want.Label}, the engine has {Main.Mode?.EngineValue.GetRawText()} and the list shows {(picker.SelectedItem as OptionViewModel)?.Label ?? "nothing"}";
            }
        }

        return null;
    }

    private async Task<string?> TierAsync()
    {
        if (Main.Tier != Tier.Simple)
        {
            await Main.SetTierAsync(Tier.Simple).ConfigureAwait(true);
        }

        int simple = ShownRows();
        await Main.SetTierAsync(Tier.Advanced).ConfigureAwait(true);
        int advanced = 0;
        if (!await WaitFor(() => (advanced = ShownRows()) > simple, TimeSpan.FromSeconds(4)).ConfigureAwait(true))
        {
            return $"Advanced shows {advanced} settings, Simple {simple}";
        }

        await Main.SetTierAsync(Tier.Simple).ConfigureAwait(true);
        return await WaitFor(() => Main.Tier == Tier.Simple && ShownRows() == simple, TimeSpan.FromSeconds(4)).ConfigureAwait(true)
            ? null
            : $"back in Simple the tier is {Main.Tier} with {ShownRows()} settings (was {simple})";
    }

    /// <summary>The renderer's statistics, or null while there is no live renderer.</summary>
    private ZsrStats? Stats()
    {
        try
        {
            return c.Renderer?.Stats();
        }
        catch (Exception e) when (e is RendererException or ObjectDisposedException)
        {
            return null;
        }
    }

    private static string Describe(ZsrStats? s) =>
        s is { } v ? $"frames {v.FramesRendered}, ingested {v.FftFramesIngested}, history {v.HistoryWidth} x {v.HistoryRows}" : "no renderer";

    private async Task<string?> AttachedAsync() =>
        await WaitFor(() => c.Waterfall.IsAttached, TimeSpan.FromSeconds(10)).ConfigureAwait(true)
            ? null
            : $"the waterfall is not attached ({(c.Renderer is null ? "no renderer" : "renderer created")})";

    /// <summary>
    /// Phase 5a P16, the Signal Finder end to end: with the radio tuned away from it, turn the
    /// finder on, wait for a listed signal at 100.2 MHz (the recording's carrier), Tune to it (the toolbar frequency moves
    /// there and the sentence is announced), turn the finder off and check it runs nothing (state off; no threads where
    /// the test hook exists). Puts back the finder's state and the frequency.
    /// </summary>
    private async Task<string?> SignalsFindAsync()
    {
        SignalsViewModel sig = Main.Signals;
        bool wasOn = sig.IsOn;
        double before = Main.TunedHz;
        string? problem = null;
        try
        {
            // Start well away from the carrier, so that Tune below is seen to move the radio.
            if (Math.Abs(before - 100_200_000) < 50_000)
            {
                EngineResult away = await Main.TuneAsync(100_200_000 - 150_000).ConfigureAwait(true);
                if (!away.Ok)
                {
                    return $"tune away from the carrier refused: {away.Status} {away.Message}";
                }

                await WaitFor(() => Math.Abs(Main.TunedHz - 100_200_000) > 50_000, TimeSpan.FromSeconds(3)).ConfigureAwait(true);
            }

            EngineResult on = await sig.Client.SetEnabledAsync(true).ConfigureAwait(true);
            if (!on.Ok)
            {
                return $"turning the finder on: {on.Status} {on.Message}";
            }

            SignalItemViewModel? row = null;
            if (!await WaitFor(() => (row = sig.Items.FirstOrDefault(i => Math.Abs(i.Hz - 100_200_000) < 2_000)) is not null, TimeSpan.FromSeconds(8)).ConfigureAwait(true))
            {
                return $"no listed signal near 100.2 MHz after 8 s ({sig.Items.Count} listed)";
            }

            string heard = "";
            void OnAnnounce(string s) => heard = s;
            sig.Announce += OnAnnounce;
            try
            {
                await sig.TuneCommand.ExecuteAsync(row).ConfigureAwait(true);
            }
            finally
            {
                sig.Announce -= OnAnnounce;
            }

            if (!await WaitFor(() => Math.Abs(Main.TunedHz - row!.Hz) < 1_000, TimeSpan.FromSeconds(3)).ConfigureAwait(true))
            {
                return $"Tune left the radio at {Main.TunedText}";
            }

            if (heard.Length == 0)
            {
                return "Tune announced nothing";
            }

            EngineResult off = await sig.Client.SetEnabledAsync(false).ConfigureAwait(true);
            if (!off.Ok)
            {
                return $"turning the finder off: {off.Status} {off.Message}";
            }

            string state = "";
            bool IsOff() => state is "\"off\"" or "null"; // a disabled instance may have no value to report
            for (int i = 0; i < 30 && !IsOff(); i++)
            {
                EngineResult<string> read = await c.Engine.GetValueJsonAsync(SignalProtocol.Owner, "state").ConfigureAwait(true);
                state = read.Ok ? read.Value ?? "" : "";
                if (!IsOff())
                {
                    await Task.Delay(100).ConfigureAwait(true);
                }
            }

            if (!IsOff())
            {
                return $"the finder's state is {state}, not off";
            }

            EngineResult<string> test = await c.Engine.CallAsync(SignalProtocol.Owner, "_test", "{}").ConfigureAwait(true);
            if (test.Ok && test.Value is not null)
            {
                using var doc = System.Text.Json.JsonDocument.Parse(test.Value);
                long threads = doc.RootElement.TryGetProperty("threads", out var th) && th.TryGetInt64(out long nt) ? nt : -1;
                if (threads != 0)
                {
                    return $"the finder is off but runs {threads} threads";
                }
            }

            Write($"INFO signals-find: {row!.Text}");
        }
        finally
        {
            EngineResult restored = await sig.Client.SetEnabledAsync(wasOn).ConfigureAwait(true);
            if (!restored.Ok)
            {
                problem = $"restoring the finder: {restored.Status} {restored.Message}";
            }

            // Always sent, and waited for: a later step (frequency-box) starts from this frequency, and the telemetry that
            // moves TunedHz lags the tune by a moment, so comparing first could skip a restore that is needed.
            await Main.TuneAsync(before).ConfigureAwait(true);
            if (!await WaitFor(() => Math.Abs(Main.TunedHz - before) < 1, TimeSpan.FromSeconds(3)).ConfigureAwait(true))
            {
                problem ??= $"the frequency did not come back to {before} (it is {Main.TunedHz})";
            }

            Write($"INFO signals-find restored: tuned {Main.TunedHz} (was {before}), offset {Main.SelectedVfo?.OffsetHz}, finder on {sig.IsOn} (was {wasOn})");
        }

        return problem;
    }

    private async Task<string?> FramesAsync() =>
        await WaitFor(() => Stats() is { FftFramesIngested: > 0, FramesRendered: > 0 }, TimeSpan.FromSeconds(10)).ConfigureAwait(true)
            ? null
            : Describe(Stats());

    /// <summary>Frames keep coming: the count rises above <paramref name="from"/> within <paramref name="timeout"/>.</summary>
    private Task<bool> FramesRiseAsync(ulong from, TimeSpan timeout) =>
        WaitFor(() => Stats() is { } s && s.FramesRendered > from, timeout);

    private async Task<string?> ResizeAsync()
    {
        if (c.Window is not MainWindow { WaterfallView: { } view })
        {
            return "the window has no waterfall view";
        }

        (int W, int H, float Scale)? before = view.SentSize;
        // A size the window doesn't have yet: a restart with the same config root restores the size saved last time.
        if (c.Window.AppWindow.Presenter is OverlappedPresenter { State: OverlappedPresenterState.Maximized } max)
        {
            max.Restore();
        }

        SizeInt32 now = c.Window.AppWindow.ClientSize;
        // Shrinking stops at the window's minimum size, which a restart (the saved, smallest size) may already be at: then grow.
        SizeInt32 target = now.Width > 1400 ? new SizeInt32(900, 600) : new SizeInt32(now.Width + 160, now.Height + 100);
        Write($"INFO waterfall-resize client {now.Width}x{now.Height} -> {target.Width}x{target.Height}, view {before}");
        c.Window.AppWindow.ResizeClient(target);
        ulong from = Stats()?.FramesRendered ?? 0;

        // The new panel size reached the renderer (zsr_resize), not only the window.
        if (!await WaitFor(() => view.SentSize is { W: > 0, H: > 0 } now && now != before, TimeSpan.FromSeconds(5)).ConfigureAwait(true))
        {
            return $"the renderer was not resized (still {before}): " + Describe(Stats());
        }

        if (Stats() is not { HistoryWidth: > 0 })
        {
            return "no waterfall history after the resize: " + Describe(Stats());
        }

        return await FramesRiseAsync(from, TimeSpan.FromSeconds(6)).ConfigureAwait(true)
            ? null
            : "no new frames after the resize: " + Describe(Stats());
    }

    /// <summary>
    /// At the 800 DIP minimum width every toolbar control stays left of the drag area and the caption buttons, and what
    /// has no room is in the "More" menu (A-I1). The window size is put back afterwards, and the full-width toolbar is
    /// checked again.
    /// </summary>
    private async Task<string?> ToolbarNarrowAsync()
    {
        if (c.Window is not MainWindow w)
        {
            return "no main window";
        }

        if (w.AppWindow.Presenter is OverlappedPresenter { State: OverlappedPresenterState.Maximized } max)
        {
            max.Restore();
        }

        SizeInt32 before = w.AppWindow.Size;
        double scale = w.Content?.XamlRoot?.RasterizationScale ?? 1;
        var narrow = new SizeInt32((int)Math.Ceiling(Services.WindowPlacement.MinWidthDip * scale), before.Height);
        w.AppWindow.Resize(narrow);
        string? problem = "not checked";
        try
        {
            bool fits = await WaitFor(() => w.AppWindow.Size.Width <= narrow.Width + 2 && (problem = w.ToolbarProblem()) is null, TimeSpan.FromSeconds(5))
                .ConfigureAwait(true);
            Write($"INFO toolbar-narrow window {w.AppWindow.Size.Width} px at {scale:0.##}, step {w.ToolbarStep}");
            if (!fits)
            {
                return $"at {w.AppWindow.Size.Width} px: {problem}";
            }

            if (w.ToolbarStep == 0)
            {
                return "an 800 DIP window shows the full toolbar, which needs about 1100 DIP";
            }
        }
        finally
        {
            w.AppWindow.Resize(before);
        }

        return await WaitFor(() => Math.Abs(w.AppWindow.Size.Width - before.Width) <= 2 && (problem = w.ToolbarProblem()) is null, TimeSpan.FromSeconds(5))
            .ConfigureAwait(true)
            ? null
            : $"back at {w.AppWindow.Size.Width} px: {problem}";
    }

    private async Task<string?> MinimiseAsync()
    {
        if (c.Window.AppWindow.Presenter is not OverlappedPresenter p)
        {
            return "the window has no overlapped presenter";
        }

        p.Minimize();

        // Minimised, the waterfall pauses: the frame count stops (two samples 300 ms apart agree).
        bool paused = false;
        DateTime end = DateTime.UtcNow + TimeSpan.FromSeconds(3);
        while (!paused && DateTime.UtcNow < end)
        {
            ulong a = Stats()?.FramesRendered ?? 0;
            await Task.Delay(TimeSpan.FromMilliseconds(300)).ConfigureAwait(true);
            paused = (Stats()?.FramesRendered ?? 0) == a;
        }

        p.Restore();
        if (!paused)
        {
            return "the waterfall kept drawing while minimised: " + Describe(Stats());
        }

        ulong from = Stats()?.FramesRendered ?? 0;
        return await FramesRiseAsync(from, TimeSpan.FromSeconds(3)).ConfigureAwait(true)
            ? null
            : "no frames within 3 s of restoring the window: " + Describe(Stats());
    }

    private async Task<string?> SnapshotAsync()
    {
        string path = Path.Combine(c.Paths.Root, "snap ζ.png");
        EngineResult r = await c.Waterfall.SnapshotAsync(path).ConfigureAwait(true);
        if (!r.Ok)
        {
            return $"snapshot failed: {r.Status} {r.Message}";
        }

        byte[] head = new byte[8];
        int read;
        using (FileStream f = File.OpenRead(path))
        {
            read = f.ReadAtLeast(head, head.Length, throwOnEndOfStream: false);
        }

        return read == 8 && head.AsSpan().SequenceEqual(PngSignature) ? null : $"{path} is not a PNG";
    }

    private static readonly byte[] PngSignature = [0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A];

    private IEnumerable<SettingViewModel> AllSettings() => c.Panel.Sections.SelectMany(s => s.Groups).SelectMany(g => g.Settings);

    private IEnumerable<SettingViewModel> ShownSettings() =>
        c.Panel.Sections.Where(s => s.IsShown).SelectMany(s => s.Groups).Where(g => g.IsShown).SelectMany(g => g.Settings).Where(v => v.IsShown);

    /// <summary>
    /// In Advanced with every section open, each shown setting has a realised row showing its kind's template (the
    /// template root's tag, and the selector counted that kind), and no setting of the real schema lacks a control.
    /// </summary>
    private async Task<string?> SettingsRenderAsync()
    {
        if (c.Window is not MainWindow { SidePanelView: { } view })
        {
            return "the window has no side panel";
        }

        string[] unsupported = [.. AllSettings().Where(v => v.Kind == ControlKind.Unsupported).Select(v => v.Id.ToString())];
        if (unsupported.Length > 0)
        {
            return $"{unsupported.Length} setting(s) have no control: {string.Join(", ", unsupported)}";
        }

        await Main.SetTierAsync(Tier.Advanced).ConfigureAwait(true);
        foreach (SectionViewModel s in c.Panel.Sections.Where(s => s.IsShown))
        {
            s.IsExpanded = true;
        }

        string? problem = "not checked";
        var sw = System.Diagnostics.Stopwatch.StartNew();
        bool ok = await WaitFor(() => (problem = CheckRows(view)) is null, TimeSpan.FromSeconds(10)).ConfigureAwait(true);
        Write($"INFO settings-render rows={view.RealisedRows().Count} shown={ShownSettings().Count()} ms={sw.ElapsedMilliseconds}");
        return ok ? null : problem;
    }

    /// <summary>
    /// Showing the settings sends nothing: with Advanced on and every section open, once each shown setting has its
    /// control (and a little longer, for late control events), no control has sent a value since startup, and the
    /// engine's spectrum rate is what it was. (Regression: a new slider whose minimum is above 0 moved its own value up
    /// to that minimum and sent it, which set <c>core/fft.rate</c> to 1 fps for good.)
    /// </summary>
    private async Task<string?> SettingsUntouchedAsync()
    {
        if (c.Window is not MainWindow { SidePanelView: { } view })
        {
            return "the window has no side panel";
        }

        var fftRate = new SettingId("core", "fft.rate");
        string rateBefore = c.Catalog.ValueOf(fftRate).GetRawText();
        Tier startTier = Main.Tier;
        (SectionViewModel Section, bool Open)[] expanded = [.. c.Panel.Sections.Select(s => (s, s.IsExpanded))];
        string? problem = "not checked";
        try
        {
            if (startTier != Tier.Advanced)
            {
                await Main.SetTierAsync(Tier.Advanced).ConfigureAwait(true); // the tier is not a control's send
            }

            foreach (SectionViewModel s in c.Panel.Sections.Where(s => s.IsShown))
            {
                s.IsExpanded = true;
            }

            if (!await WaitFor(() => (problem = CheckRows(view)) is null, TimeSpan.FromSeconds(10)).ConfigureAwait(true))
            {
                return problem;
            }

            await Task.Delay(TimeSpan.FromSeconds(1.5)).ConfigureAwait(true);
        }
        finally
        {
            foreach ((SectionViewModel section, bool open) in expanded)
            {
                section.IsExpanded = open;
            }

            if (startTier != Tier.Advanced)
            {
                await Main.SetTierAsync(startTier).ConfigureAwait(true);
            }
        }

        string rateAfter = c.Catalog.ValueOf(fftRate).GetRawText();
        Write($"INFO settings-untouched tier={startTier} rows={view.RealisedRows().Count} sent={c.SettingsSent.Count} fft.rate={rateBefore}->{rateAfter}");
        if (c.SettingsSent.Count > 0)
        {
            return $"controls sent {string.Join(", ", c.SettingsSent.Distinct())} with no user input";
        }

        if (rateAfter != rateBefore)
        {
            return $"core/fft.rate changed from {rateBefore} to {rateAfter}";
        }

        // The preset picker on the toolbar (loaded, showing its current preset) applied nothing either.
        if (c.PresetApplier is not { } applier || c.PresetPicker is not { } presets)
        {
            return "the presets were not built at startup";
        }

        if (!await WaitFor(() => c.Window is MainWindow { ToolbarPresetPicker: { } p } w && ReferenceEquals(p.SelectedItem, w.PresetShown), IoWait).ConfigureAwait(true))
        {
            return "the preset picker never showed the current preset";
        }

        await Task.Delay(TimeSpan.FromSeconds(0.5)).ConfigureAwait(true);
        return applier.AppliedCount == 0 && c.Store.Current.LastPreset is null
            ? null
            : $"the preset picker applied {applier.AppliedCount} preset(s) (last {c.Store.Current.LastPreset ?? "none"}) with no user input";
    }

    private string? CheckRows(SidePanel view)
    {
        if (Main.Tier != Tier.Advanced)
        {
            return $"the tier is {Main.Tier}";
        }

        var rows = new Dictionary<SettingViewModel, SettingRow>();
        foreach (SettingRow r in view.RealisedRows())
        {
            rows.TryAdd(r.Setting!, r);
        }

        int checkedRows = 0;
        foreach (SettingViewModel v in ShownSettings())
        {
            if (!rows.TryGetValue(v, out SettingRow? row))
            {
                return $"{v.Id} ({v.Kind}) has no realised row ({rows.Count} rows realised)";
            }

            if (row.Visibility != Visibility.Visible || row.TemplateKind != v.Kind || row.RealisedKind != v.Kind.ToString())
            {
                return $"{v.Id}: a {v.Kind} row shows {row.RealisedKind ?? "no template"} (visible: {row.Visibility == Visibility.Visible})";
            }

            // The counts are cumulative since startup, so this only shows the selector chose the kind at some point;
            // the realised template's Tag above is the real proof.
            if (SettingTemplateSelector.LastSelections.GetValueOrDefault(v.Kind) == 0)
            {
                return $"{v.Id}: the selector never chose the {v.Kind} template";
            }

            checkedRows++;
        }

        return checkedRows > 0 ? null : "no setting is shown";
    }

    /// <summary>
    /// The real controls follow the view-model: a row re-templates when its kind changes (a list becomes segments and
    /// back), and a value the view-model changes back within the same change (int rounding) is what the box shows.
    /// </summary>
    private async Task<string?> SettingsControlsAsync()
    {
        if (c.Window is not MainWindow { SidePanelView: { } view })
        {
            return "the window has no side panel";
        }

        // 1. Kind change: an enum's options change between many (a list) and a few short ones (segments).
        SettingViewModel? list = c.Panel.Find(new SettingId(AppDisplaySchema.Owner, "palette")) is { Kind: ControlKind.Choice or ControlKind.Segmented } p
            ? p
            : ShownSettings().FirstOrDefault(v => v.Kind is ControlKind.Choice or ControlKind.Segmented);
        if (list is null)
        {
            return "no list setting is shown";
        }

        SettingDescriptor original = list.Descriptor;
        ControlKind before = list.Kind;
        SettingOption[] options = before == ControlKind.Choice
            ? [new("a", "A", ""), new("b", "B", "")]
            : [.. Enumerable.Range(1, 6).Select(i => new SettingOption("o" + i, "Option " + i, ""))];
        try
        {
            list.UpdateDescriptor(original with { Options = options });
            string want = list.Kind.ToString();
            if (list.Kind == before)
            {
                return $"{list.Id}: the new options did not change its kind ({before})";
            }

            if (!await WaitFor(() => view.RowOf(list)?.RealisedKind == want, TimeSpan.FromSeconds(3)).ConfigureAwait(true))
            {
                return $"{list.Id}: changed to {want}, but its row shows {view.RowOf(list)?.RealisedKind ?? "nothing"}";
            }
        }
        finally
        {
            list.UpdateDescriptor(original);
        }

        if (!await WaitFor(() => view.RowOf(list)?.RealisedKind == before.ToString(), TimeSpan.FromSeconds(3)).ConfigureAwait(true))
        {
            return $"{list.Id}: back to {before}, but its row shows {view.RowOf(list)?.RealisedKind ?? "nothing"}";
        }

        // 2. Same-tick snap-back: a whole-number setting given a fraction rounds it at once; the box must show that.
        SettingViewModel? snap = c.Panel.Find(new SettingId("Radio", "snapInterval"));
        if (snap is not { Kind: ControlKind.Number } || snap.Descriptor.Type != SettingType.Int)
        {
            return "Radio/snapInterval is not a whole-number box";
        }

        if (view.RowOf(snap) is not { } row || SettingRow.FindControl<NumberBox>(row) is not { } box)
        {
            return "Radio/snapInterval has no number box";
        }

        double start = snap.NumberValue;
        double typed = start + 0.4; // rounds back to the value it had: the control must show the snap-back
        double expect = Math.Round(typed, MidpointRounding.AwayFromZero);
        box.Value = typed; // as if typed and committed
        bool shown = await WaitFor(() => box.Value == expect && snap.NumberValue == expect, TimeSpan.FromSeconds(2)).ConfigureAwait(true);
        string seen = $"the box shows {box.Value} and the setting {snap.NumberValue} after {typed}";
        box.Value = start;
        if (!shown)
        {
            return seen + $" (expected {expect})";
        }

        // 3. A number measured in Hz reads as a frequency ("100 kHz", not "100000").
        string hzText = FrequencyText.Short(start, UiFormat.Culture);
        if (!await WaitFor(() => box.Text == hzText, TimeSpan.FromSeconds(2)).ConfigureAwait(true))
        {
            return $"Radio/snapInterval reads '{box.Text}', not '{hzText}'";
        }

        // 4. A File row's path is trimmed in the middle to fit its box, never also clipped at the end.
        if (ShownSettings().FirstOrDefault(v => v.Kind == ControlKind.File && v.TextValue.Length > 0) is not { } file)
        {
            Write("INFO settings-controls: no File row with a path is shown");
            return null;
        }

        if (view.RowOf(file) is not { } fileRow || SettingRow.FindControl<TextBox>(fileRow) is not { } pathBox)
        {
            return $"{file.Id} has no path box";
        }

        bool fits = await WaitFor(
            () => SettingTemplates.PathArea(pathBox) > 0
                && SettingTemplates.TextWidth(pathBox, pathBox.Text) <= SettingTemplates.PathArea(pathBox)
                && (pathBox.Text == file.TextValue || pathBox.Text.Contains('…', StringComparison.Ordinal)),
            TimeSpan.FromSeconds(2)).ConfigureAwait(true);
        string shownPath = $"'{pathBox.Text}' ({SettingTemplates.TextWidth(pathBox, pathBox.Text):0} px of {SettingTemplates.PathArea(pathBox):0} px)";
        Write($"INFO settings-controls path box shows {shownPath}");
        return fits ? null : $"{file.Id}'s path doesn't fit its box: {shownPath}";
    }

    /// <summary>The bound of each self-test wait that may stall on a slow runner (R14).</summary>
    private static readonly TimeSpan IoWait = TimeSpan.FromSeconds(25);

    /// <summary>
    /// Help opens and sends nothing: the bandwidth help flyout opens with the descriptor's detail on its card, then opens
    /// and closes five more times, and no control sent a value meanwhile.
    /// </summary>
    private async Task<string?> HelpFlyoutAsync()
    {
        if (c.Window is not MainWindow { SidePanelView: { } view })
        {
            return "the window has no side panel";
        }

        if (c.Panel.Find(new SettingId("Radio", "bandwidth")) is not { } bw)
        {
            return "Radio/bandwidth has no row";
        }

        Services.HelpPresenter help = c.HelpPresenter;
        FrameworkElement anchor = view.RowOf(bw) is { IsLoaded: true } row ? row : view;
        int sent = c.SettingsSent.Count;
        string detail = bw.Descriptor.Help.Detail;
        help.Show(bw, anchor);
        if (!await WaitFor(() => help.IsOpen && help.Card is { } card && card.Text.Contains(detail, StringComparison.Ordinal), IoWait).ConfigureAwait(true))
        {
            return $"the flyout is {(help.IsOpen ? "open" : "not open")}, its card says '{OneLine(help.Card?.Text ?? "nothing")}'";
        }

        for (int i = 0; i < 5; i++)
        {
            help.Close();
            if (!await WaitFor(() => !help.IsOpen, IoWait).ConfigureAwait(true))
            {
                return $"close {i + 1}: the flyout stayed open";
            }

            help.Show(bw, anchor);
            if (!await WaitFor(() => help.IsOpen, IoWait).ConfigureAwait(true))
            {
                return $"open {i + 2}: the flyout did not open";
            }
        }

        help.Close();
        if (!await WaitFor(() => !help.IsOpen, IoWait).ConfigureAwait(true))
        {
            return "the last close left the flyout open";
        }

        Write($"INFO help-flyout opened={help.OpenedCount} sent={sent}->{c.SettingsSent.Count}");
        return c.SettingsSent.Count == sent ? null : $"help sent {string.Join(", ", c.SettingsSent.Skip(sent))}";
    }

    /// <summary>The realised bandwidth row's hover text says what its value is now ("Now: …").</summary>
    private Task<string?> TooltipTextAsync()
    {
        if (c.Window is not MainWindow { SidePanelView: { } view })
        {
            return Task.FromResult<string?>("the window has no side panel");
        }

        if (c.Panel.Find(new SettingId("Radio", "bandwidth")) is not { } bw || view.RowOf(bw) is not { } row)
        {
            return Task.FromResult<string?>("Radio/bandwidth has no realised row");
        }

        string? text = row.BuildTooltipText();
        return Task.FromResult(text is not null && text.Contains("Now: ", StringComparison.Ordinal) && text.StartsWith(bw.Label, StringComparison.Ordinal)
            ? null
            : $"the bandwidth row's tooltip is '{OneLine(text ?? "nothing")}'");
    }

    /// <summary>The preset picker shows the current preset (Custom on a fresh root) and has applied nothing.</summary>
    private async Task<string?> PresetPickerAsync()
    {
        if (c.Window is not MainWindow { ToolbarPresetPicker: { } picker } w || c.PresetPicker is not { } presets || c.PresetApplier is not { } applier)
        {
            return "no preset picker";
        }

        if (presets.Items.Count < 2)
        {
            return $"the picker lists {presets.Items.Count} item(s): the shipped presets were not read from {ShellComposition.ShippedPresetsDir}";
        }

        bool shown = await WaitFor(() => ReferenceEquals(picker.SelectedItem, w.PresetShown) && picker.Items.Count == presets.Items.Count, IoWait).ConfigureAwait(true);
        Write($"INFO preset-picker items={presets.Items.Count} current={presets.Current.Id} shown={w.PresetShown?.Id ?? "placeholder"} applied={applier.AppliedCount}");
        if (!shown)
        {
            return $"the picker shows {(picker.SelectedItem as Shell.Presets.PresetItem)?.Label ?? "nothing"}, not {w.PresetShown?.Label ?? "its placeholder"}";
        }

        return applier.AppliedCount == 0 ? null : $"{applier.AppliedCount} preset(s) applied with no user input";
    }

    /// <summary>
    /// The title bar: each shown toolbar control takes clicks through the caption, nothing passes through over the caption
    /// buttons, and while the palette is open the whole row passes through (a click there closes it).
    /// </summary>
    private async Task<string?> TitleBarRegionsAsync()
    {
        if (c.Window is not MainWindow w)
        {
            return "no main window";
        }

        string? problem = "not checked";
        if (!await WaitFor(() => (problem = w.TitleBarProblem()) is null, IoWait).ConfigureAwait(true))
        {
            return problem;
        }

        Write($"INFO title-bar-regions closed: {w.TitleBarRegions.LastPassthrough.Count} rect(s), step {w.ToolbarStep}");
        c.Palette.Open();
        try
        {
            if (!await WaitFor(() => (problem = w.TitleBarProblem()) is null, IoWait).ConfigureAwait(true))
            {
                return "palette open: " + problem;
            }
        }
        finally
        {
            c.Palette.Close();
        }

        return await WaitFor(() => (problem = w.TitleBarProblem()) is null && w.TitleBarRegions.LastPassthrough.Count > 1, IoWait).ConfigureAwait(true)
            ? null
            : "palette closed again: " + problem;
    }

    /// <summary>
    /// A user's pick of Airband on the File source (a recording whose centre can't move): the mode becomes AM and the result
    /// says the frequency couldn't be tuned. Then puts back what it changed: the mode (WFM) and the bandwidth, step and
    /// de-emphasis read before, the band plan and the last preset (R39).
    /// </summary>
    private async Task<string?> PresetApplyAsync()
    {
        if (c.PresetPicker is not { } presets || c.PresetApplier is not { } applier)
        {
            return "no preset picker";
        }

        if (presets.Items.FirstOrDefault(i => i.Id == "airband") is not { } airband)
        {
            return "no Airband preset";
        }

        string? radio = Main.SelectedVfo?.Name ?? Main.Sync.RadioInstances.Order(StringComparer.Ordinal).FirstOrDefault();
        if (radio is null)
        {
            return "no radio";
        }

        string[] keys = ["mode", "bandwidth", "snapInterval", "deemphasis"];
        Dictionary<string, string> before = keys
            .Select(k => (k, v: c.Catalog.ValueOf(new SettingId(radio, k))))
            .Where(x => x.v.ValueKind is not (System.Text.Json.JsonValueKind.Undefined or System.Text.Json.JsonValueKind.Null))
            .ToDictionary(x => x.k, x => x.v.GetRawText());
        string bandPlan = c.Store.Current.Display.BandPlan;
        string? lastPreset = c.Store.Current.LastPreset;
        int count = applier.AppliedCount;

        Shell.Presets.PresetResult? result = null;
        void OnApplied(Shell.Presets.PresetResult r) => result = r;
        presets.Applied += OnApplied;
        string? problem = null;
        try
        {
            await presets.ChooseCommand.ExecuteAsync(airband).ConfigureAwait(true);
            if (!await WaitFor(() => ModeOf(radio) == "\"AM\"" && result is not null, IoWait).ConfigureAwait(true))
            {
                problem = $"after choosing Airband the mode is {ModeOf(radio)}, result {result?.Outcome.ToString() ?? "none"}";
            }
            else if (result!.Outcome != Shell.Presets.PresetOutcome.AppliedNotTuned)
            {
                problem = $"Airband on the File source gave {result.Outcome}: {result.Message}";
            }
            else if (applier.AppliedCount != count + 1 || c.Store.Current.LastPreset != "airband" || presets.Current.Id != "airband")
            {
                problem = $"after Airband: applied {applier.AppliedCount - count}, last preset {c.Store.Current.LastPreset ?? "none"}, current {presets.Current.Id}";
            }
            else
            {
                Write($"INFO preset-apply {result.Outcome}: {OneLine(result.Message)}");
            }
        }
        finally
        {
            presets.Applied -= OnApplied;
            string? restore = await RestoreRadioAsync(radio, before, bandPlan, lastPreset).ConfigureAwait(true);
            problem ??= restore;
        }

        return problem;
    }

    private string ModeOf(string radio) => c.Catalog.ValueOf(new SettingId(radio, "mode")).GetRawText();

    /// <summary>Puts the radio's mode and its bandwidth, step and de-emphasis, the band plan and the last preset back.</summary>
    private async Task<string?> RestoreRadioAsync(string radio, Dictionary<string, string> before, string bandPlan, string? lastPreset)
    {
        var problems = new List<string>();
        foreach (string key in new[] { "mode", "bandwidth", "snapInterval", "deemphasis" })
        {
            if (!before.TryGetValue(key, out string? json) || c.Catalog.ValueOf(new SettingId(radio, key)).GetRawText() == json)
            {
                continue;
            }

            EngineResult r = await c.Engine.SetValueAsync(radio, key, json).ConfigureAwait(true);
            if (!r.Ok)
            {
                problems.Add($"{key}: {r.Status} {r.Message}");
            }
            else if (key == "mode" && !await WaitFor(() => ModeOf(radio) == json, IoWait).ConfigureAwait(true))
            {
                problems.Add($"the mode stayed {ModeOf(radio)}, not {json}");
            }
        }

        if (c.Store.Current.Display.BandPlan != bandPlan)
        {
            var done = new TaskCompletionSource<EngineResult>();
            c.DisplayBackend.Set(new SettingId(AppDisplaySchema.Owner, "bandPlan"), "\"" + System.Text.Json.JsonEncodedText.Encode(bandPlan).ToString() + "\"", r => done.TrySetResult(r));
            EngineResult r = await done.Task.ConfigureAwait(true);
            if (!r.Ok)
            {
                problems.Add($"band plan: {r.Message}");
            }
        }

        c.Store.Update(a => a.LastPreset = lastPreset);
        c.PresetPicker?.Recompute();
        if (problems.Count == 0 && !await WaitFor(() => before.All(kv => c.Catalog.ValueOf(new SettingId(radio, kv.Key)).GetRawText() == kv.Value)
            && c.Store.Current.Display.BandPlan == bandPlan, IoWait).ConfigureAwait(true))
        {
            problems.Add("the radio and band plan were not put back: " + string.Join(", ", before.Select(kv => $"{kv.Key} {c.Catalog.ValueOf(new SettingId(radio, kv.Key)).GetRawText()} (was {kv.Value})")));
        }

        return problems.Count == 0 ? null : "restoring: " + string.Join("; ", problems);
    }

    /// <summary>
    /// Sections reorder through the view-model, which saves the order: by keyboard ("Move up"/"Move down") and after a
    /// drag (the list moves the item itself; the panel then applies it).
    /// </summary>
    private Task<string?> SettingsReorderAsync()
    {
        if (c.Window is not MainWindow { SidePanelView: { } view })
        {
            return Task.FromResult<string?>("the window has no side panel");
        }

        var shown = c.Panel.Sections.Where(s => s.IsShown).ToList();
        if (shown.Count < 3)
        {
            return Task.FromResult<string?>($"only {shown.Count} sections are shown");
        }

        // Keyboard: the second shown section moves above the first.
        SectionViewModel second = shown[1];
        if (!view.MoveSectionBy(second, -1))
        {
            return Task.FromResult<string?>($"Move up on {second.Title} did nothing");
        }

        string? problem = CheckOrder(second, shown[0], "Move up");
        if (problem is not null)
        {
            return Task.FromResult<string?>(problem);
        }

        // Drag: the list has already moved the third shown section to the top; the panel applies and saves it.
        SectionViewModel third = shown[2];
        int from = c.Panel.Sections.IndexOf(third);
        c.Panel.Sections.Move(from, 0);
        view.ApplyReorder(third, from);
        return Task.FromResult(CheckOrder(third, second, "a drag"));
    }

    /// <summary>Null when <paramref name="a"/> is now before <paramref name="b"/>, both in the list and in the saved order.</summary>
    private string? CheckOrder(SectionViewModel a, SectionViewModel b, string how)
    {
        int ia = c.Panel.Sections.IndexOf(a), ib = c.Panel.Sections.IndexOf(b);
        if (ia < 0 || ib < 0 || ia > ib)
        {
            return $"after {how}, {a.Title} is at {ia} and {b.Title} at {ib}";
        }

        List<string> saved = c.Store.Current.SectionOrder;
        int sa = saved.IndexOf(a.Id), sb = saved.IndexOf(b.Id);
        return sa >= 0 && sb >= 0 && sa < sb ? null : $"after {how}, the saved order is {string.Join(",", saved)}";
    }

    /// <summary>
    /// The toolbar frequency box: quick steps add up from the box's own pending value and a late echo doesn't move it
    /// (a standalone box, no engine round trip), and a real tune while the user's text is half-typed leaves the text.
    /// </summary>
    private async Task<string?> FrequencyBoxAsync()
    {
        if (c.Window is not MainWindow { ToolbarFrequencyBox: { } toolbar })
        {
            return "the window has no frequency box";
        }

        // 1. Five steps with no dispatcher turn in between, then a late echo of the first one.
        const double start = 100_000_000, step = 1_000;
        var box = new FrequencyBox { IsToolbar = true, Value = start };
        var commits = new List<double>();
        box.Committed += (_, hz) => commits.Add(hz);
        for (int i = 0; i < 5; i++)
        {
            box.StepForTest(1, step);
        }

        double[] want = [.. Enumerable.Range(1, 5).Select(i => start + (i * step))];
        if (!commits.SequenceEqual(want))
        {
            return $"five quick steps committed {string.Join(", ", commits)}";
        }

        box.Value = start + step; // the echo of the first step arrives late
        if (box.Text != Shell.Text.FrequencyText.Toolbar(start + (5 * step), UiFormat.Culture))
        {
            return $"a late echo moved the stepping box to {box.Text}";
        }

        box.Value = start + (5 * step);
        if (!await WaitFor(() => box.Text == Shell.Text.FrequencyText.Toolbar(start + (5 * step), UiFormat.Culture), TimeSpan.FromSeconds(2)).ConfigureAwait(true))
        {
            return $"after the last echo the box shows {box.Text}";
        }

        // 2. Half-typed text survives a real tune.
        c.Log.Info("self-test: toolbar frequency box geometry: " + toolbar.DescribeGeometry());
        toolbar.TypeForTest("7074");
        if (!await WaitFor(() => toolbar.HintText == "→ 7.074 GHz", TimeSpan.FromSeconds(2)).ConfigureAwait(true))
        {
            return $"typing 7074 previews '{toolbar.HintText}'";
        }

        double before = Main.TunedHz;
        EngineResult r = await Main.TuneAsync(before - 100_000).ConfigureAwait(true);
        if (!r.Ok)
        {
            return $"tune refused: {r.Status} {r.Message}";
        }

        if (!await WaitFor(() => Main.TunedHz != before && toolbar.Value == Main.TunedHz, TimeSpan.FromSeconds(4)).ConfigureAwait(true))
        {
            return $"the tune did not reach the box (tuned {Main.TunedHz}, box value {toolbar.Value})";
        }

        if (toolbar.Text != "7074" || toolbar.HintText != "→ 7.074 GHz")
        {
            return $"a tune replaced the half-typed text: '{toolbar.Text}', hint '{toolbar.HintText}'";
        }

        toolbar.Revert();
        return await WaitFor(() => toolbar.Text == Shell.Text.FrequencyText.Toolbar(Main.TunedHz, UiFormat.Culture), TimeSpan.FromSeconds(2)).ConfigureAwait(true)
            ? null
            : $"Escape shows '{toolbar.Text}', not the tuned {Main.TunedHz}";
    }

    /// <summary>The palette's own frequency result tunes: the earlier tune step left 100.200, so a no-op fails.</summary>
    private async Task<string?> PaletteAsync()
    {
        string before = Main.TunedText;
        c.Palette.Open();
        c.Palette.Query = "100.1";
        if (c.Palette.Results.Count == 0 || c.Palette.Results[0].Kind != Shell.Palette.PaletteItemKind.Frequency)
        {
            c.Palette.Close();
            return $"\"100.1\" gives {c.Palette.Results.Count} results, the first not a frequency";
        }

        await c.Palette.ExecuteSelectedAsync().ConfigureAwait(true);
        if (c.Palette.IsOpen)
        {
            return "the palette stayed open after running a result";
        }

        return await WaitFor(() => Main.TunedText.StartsWith("100.100", StringComparison.Ordinal) && Main.TunedText != before, TimeSpan.FromSeconds(5)).ConfigureAwait(true)
            ? null
            : $"the frequency is {Main.TunedText} (was {before})";
    }

    private Task<string?> PaletteSearchAsync()
    {
        c.Palette.Open();
        c.Palette.Query = "squelch";
        int n = c.Palette.Results.Count;
        c.Palette.Close();
        return Task.FromResult(n >= 1 ? null : "\"squelch\" found nothing");
    }

    /// <summary>
    /// Imports an SDR++ frequency manager file written under the config root (as Bookmarks → Import… does), checks the
    /// list appears with its bookmarks and that its chips reach the waterfall, then deletes the list again.
    /// </summary>
    private async Task<string?> BookmarksImportAsync()
    {
        const string list = "Self-test import";
        string path = Path.Combine(c.Paths.Root, "frequency_manager_config.json");
        File.WriteAllText(path,
            "{\"lists\":{\"" + list + "\":{\"showOnWaterfall\":true,\"bookmarks\":{\"Self-test A\":{\"frequency\":100500000,\"bandwidth\":150000,\"mode\":1},"
            + "\"Self-test B\":{\"frequency\":100700000,\"bandwidth\":150000,\"mode\":1}}}},\"selectedList\":\"" + list + "\",\"bookmarkDisplayMode\":1}", Utf8);
        BookmarksViewModel b = Main.Bookmarks;
        try
        {
            ImportSummary s = await b.ImportFileAsync(path).ConfigureAwait(true);
            if (!s.Ok || s.Added != 2)
            {
                return $"the import said \"{s.Text}\" (added {s.Added})";
            }

            if (!b.Lists.Any(l => l.Name == list && l.Count == 2))
            {
                return "the imported list isn't in the section";
            }

            return await WaitFor(() => Main.WaterfallChips.Any(x => x.Name == "Self-test B"), TimeSpan.FromSeconds(3)).ConfigureAwait(true)
                ? null
                : $"the imported bookmarks didn't reach the waterfall ({Main.WaterfallChips.Count} chips)";
        }
        finally
        {
            c.Bookmarks.DeleteList(list);
            File.Delete(path);
        }
    }

    /// <summary>The folder the recorder self-test steps record into (under the config root).</summary>
    internal const string RecordAudioFolder = "recordings-selftest";

    /// <summary>The folder <c>record-close</c> records into (under the config root; SelfTestTests reads it).</summary>
    internal const string RecordCloseFolder = "recordings-close";

    /// <summary>
    /// Sets the recorder folder under the config root, presses Record (the toolbar's path), waits for the recording and
    /// some bytes, stops, and checks the file is in the Recordings list with a readable header; puts the folder back.
    /// </summary>
    private async Task<string?> RecordAudioAsync()
    {
        if (string.IsNullOrEmpty(cl.ConfigRoot))
        {
            // Only ever in an isolated --config-root: these steps set the recorder folder and write files.
            Write("INFO RecordAudioAsync: skipped (no --config-root)");
            return null;
        }

        RecorderViewModel r = Main.Recorder;
        if (!r.IsAvailable)
        {
            return "the engine has no recorder";
        }

        if (c.Window is not MainWindow w)
        {
            return "no main window";
        }

        if ((Main.RunState != RunState.Running || Main.SelectedSource != "File") && (await StartRadioAsync().ConfigureAwait(true)) is { } notStarted)
        {
            return notStarted;
        }

        var folderId = new SettingId(RecorderViewModel.Owner, "folder");
        string folderBefore = c.Catalog.ValueOf(folderId).GetRawText();
        string dir = Path.Combine(c.Paths.Root, RecordAudioFolder);
        EngineResult set = await c.Engine.SetValueAsync(RecorderViewModel.Owner, "folder", MainViewModel.JsonString(dir)).ConfigureAwait(true);
        if (!set.Ok)
        {
            return "the recorder refused the folder: " + set.Message;
        }

        try
        {
            if (!await WaitFor(() => r.Folder == dir && r.CanToggle, TimeSpan.FromSeconds(3)).ConfigureAwait(true))
            {
                return $"the recorder shows the folder {r.Folder} (can toggle {r.CanToggle})";
            }

            w.ToggleRecording();
            if (!await WaitFor(() => r.IsRecording && r.StatusText.Contains("Recording", StringComparison.Ordinal)
                && c.Catalog.TelemetryOf(new SettingId(RecorderViewModel.Owner, "fileBytes")) is { ValueKind: System.Text.Json.JsonValueKind.Number } b && b.GetDouble() > 0,
                TimeSpan.FromSeconds(8)).ConfigureAwait(true))
            {
                return $"the recording didn't start or grow (recording {r.IsRecording}, status \"{r.StatusText}\", status bar \"{Main.Status.Message}\")";
            }

            await Task.Delay(1000).ConfigureAwait(true);
            w.ToggleRecording();
            if (!await WaitFor(() => !r.IsRecording, TimeSpan.FromSeconds(5)).ConfigureAwait(true))
            {
                return "the recording didn't stop";
            }

            await r.RefreshRecentAsync().ConfigureAwait(true);
            Shell.Recording.RecordingFile? f = r.Recent.FirstOrDefault();
            Write($"INFO record-audio {f?.Name} {f?.Bytes} bytes, {f?.Length}, readable {f?.Readable}");
            return f is { Kind: Shell.Recording.RecordingKind.Audio, Readable: true, Bytes: > 44 }
                ? null
                : $"the Recordings list has {(f is null ? "nothing" : f.Name + " (" + f.Kind + ", readable " + f.Readable + ")")} in {dir}";
        }
        finally
        {
            if (r.IsRecording)
            {
                await c.Engine.InvokeActionAsync(RecorderViewModel.Owner, "stop").ConfigureAwait(true);
            }

            await c.Engine.SetValueAsync(RecorderViewModel.Owner, "folder", folderBefore).ConfigureAwait(true);
            await r.RefreshRecentAsync().ConfigureAwait(true);
        }
    }

    /// <summary>Starts a recording under the config root and leaves it running: the close path must finalise it.</summary>
    private async Task<string?> RecordCloseAsync()
    {
        if (string.IsNullOrEmpty(cl.ConfigRoot))
        {
            // Only ever in an isolated --config-root: these steps set the recorder folder and write files.
            Write("INFO RecordCloseAsync: skipped (no --config-root)");
            return null;
        }

        RecorderViewModel r = Main.Recorder;
        if (!r.IsAvailable)
        {
            return "the engine has no recorder";
        }

        if ((Main.RunState != RunState.Running || Main.SelectedSource != "File") && (await StartRadioAsync().ConfigureAwait(true)) is { } notStarted)
        {
            return notStarted;
        }

        string dir = Path.Combine(c.Paths.Root, RecordCloseFolder);
        EngineResult set = await c.Engine.SetValueAsync(RecorderViewModel.Owner, "folder", MainViewModel.JsonString(dir)).ConfigureAwait(true);
        if (!set.Ok)
        {
            return "the recorder refused the folder: " + set.Message;
        }

        if (!await WaitFor(() => r.Folder == dir && r.CanToggle, TimeSpan.FromSeconds(3)).ConfigureAwait(true))
        {
            return $"the recorder shows the folder {r.Folder}";
        }

        await r.ToggleCommand.ExecuteAsync(null).ConfigureAwait(true);
        bool growing = await WaitFor(() => r.IsRecording
            && c.Catalog.TelemetryOf(new SettingId(RecorderViewModel.Owner, "fileBytes")) is { ValueKind: System.Text.Json.JsonValueKind.Number } b && b.GetDouble() > 0,
            TimeSpan.FromSeconds(8)).ConfigureAwait(true);
        Write($"INFO record-close recording into {dir}: {growing}");
        return growing ? null : $"the recording didn't start (status bar \"{Main.Status.Message}\")";
    }

    private const string PagerInstance = "Pager Decoder";

    /// <summary>The synthetic pager recording beside the app (Debug and Release builds; never packaged, ruling I5).</summary>
    private static string PagerFixture => Path.Combine(AppContext.BaseDirectory, "selftest", "pocsag-synthetic-48k.wav");

    /// <summary>
    /// The pager decoder end to end on the synthetic recording (Phase 4a Task 9): the File source plays it, the notice is
    /// accepted for this run only (never saved, I5), the decoder is turned on and moved 12.5 kHz up, the table shows
    /// "ZEESDR TEST 1" within 15 s, then it is turned off: the table and the decoder's VFO are gone. The source, its file,
    /// following and the run state are put back. Skipped (and passed) when the recording isn't there.
    /// </summary>
    private async Task<string?> PagerDecodeAsync()
    {
        if (!File.Exists(PagerFixture))
        {
            Write("INFO pager-decode: skipped (fixture absent)");
            return null;
        }

        if (string.IsNullOrEmpty(cl.ConfigRoot))
        {
            Write("INFO pager-decode: skipped (no --config-root)");
            return null;
        }

        DecodersViewModel d = Main.Decoders;
        if (d.Card(PagerInstance) is not { } card)
        {
            return "the engine has no pager decoder";
        }

        string? sourceBefore = Main.SelectedSource;
        bool wasRunning = Main.RunState == RunState.Running;
        string pathBefore = c.Catalog.ValueOf(new SettingId("source.File", "path")).GetRawText();
        bool followBefore = c.Store.Current.DecodersFollowRadio;
        try
        {
            if (Main.RunState == RunState.Running && Main.StartStopCommand.CanExecute(null))
            {
                Main.StartStopCommand.Execute(null);
                await WaitFor(() => Main.RunState != RunState.Running, TimeSpan.FromSeconds(5)).ConfigureAwait(true);
            }

            await Main.SelectSourceAsync("File").ConfigureAwait(true);
            EngineResult path = await c.Engine.SetValueAsync("source.File", "path", MainViewModel.JsonString(PagerFixture)).ConfigureAwait(true);
            if (!path.Ok)
            {
                return "the File source refused the recording: " + path.Message;
            }

            if ((await StartRadioAsync().ConfigureAwait(true)) is { } notStarted)
            {
                return notStarted;
            }

            d.Settings.SetFollowRadio(false); // the decoder sits on the page, not on the radio
            d.AcceptNoticeForSelfTest();
            if (!await d.TurnOnAsync(card).ConfigureAwait(true))
            {
                return $"the pager decoder didn't turn on: {card.Error}";
            }

            EngineResult moved = await c.Engine.SetVfoOffsetAsync(PagerInstance, 12_500).ConfigureAwait(true);
            if (!moved.Ok)
            {
                return "the decoder couldn't move to the page: " + moved.Message;
            }

            bool decoded = await WaitFor(() => d.Pane.Tab(PagerInstance)?.Table("messages")?.Rows.Any(r => r.Cells.Count > 5 && r.Cells[5] == "ZEESDR TEST 1") == true,
                TimeSpan.FromSeconds(15)).ConfigureAwait(true);
            Write($"INFO pager-decode: {(decoded ? "decoded" : "nothing decoded")}; status \"{card.Status}\"");
            if (!decoded)
            {
                return $"no \"ZEESDR TEST 1\" row within 15 s (status \"{card.Status}\")";
            }

            await d.TurnOffAsync(card).ConfigureAwait(true);
            if (d.Pane.Tab(PagerInstance) is not null || card.IsOn)
            {
                return "the decoder's tab is still there after Turn off";
            }

            return await WaitFor(() => !Main.AllVfos.ContainsKey(PagerInstance), TimeSpan.FromSeconds(3)).ConfigureAwait(true)
                ? null
                : "the decoder's VFO is still there after Turn off";
        }
        finally
        {
            if (card.IsOn)
            {
                await d.TurnOffAsync(card).ConfigureAwait(true);
            }

            d.Settings.SetFollowRadio(followBefore);
            if (Main.RunState == RunState.Running && Main.StartStopCommand.CanExecute(null))
            {
                Main.StartStopCommand.Execute(null);
                await WaitFor(() => Main.RunState != RunState.Running, TimeSpan.FromSeconds(5)).ConfigureAwait(true);
            }

            await c.Engine.SetValueAsync("source.File", "path", pathBefore).ConfigureAwait(true);
            if (sourceBefore is { } s && s != Main.SelectedSource)
            {
                await Main.SelectSourceAsync(s).ConfigureAwait(true);
            }

            if (wasRunning && Main.StartStopCommand.CanExecute(null))
            {
                Main.StartStopCommand.Execute(null);
            }
        }
    }

    /// <summary>
    /// The owner's CPU rule: a decoder that is off runs nothing. Each decoder card that is off answers its test-only
    /// <c>_test</c> method (Debug engines) with no running blocks and no threads. Skipped where the method doesn't exist.
    /// </summary>
    private async Task<string?> DecodersOffCostAsync()
    {
        int checkedCount = 0;
        foreach (DecoderCardViewModel card in Main.Decoders.Cards.Where(x => !x.IsOn))
        {
            EngineResult<string> r = await c.Engine.CallAsync(card.Instance, "_test", "{}").ConfigureAwait(true);
            if (r.Status == EngineStatus.NotFound)
            {
                continue; // a Release engine has no test hooks
            }

            if (!r.Ok || r.Value is null)
            {
                Write($"INFO decoders-off-cost: {card.Instance} has no test hook here ({r.Status})");
                continue;
            }

            using var doc = System.Text.Json.JsonDocument.Parse(r.Value);
            long blocks = doc.RootElement.TryGetProperty("runningBlocks", out var b) && b.TryGetInt64(out long nb) ? nb : -1;
            long threads = doc.RootElement.TryGetProperty("threads", out var th) && th.TryGetInt64(out long nt) ? nt : -1;
            if (blocks != 0 || threads != 0)
            {
                return $"{card.Instance} is off but runs {blocks} blocks and {threads} threads";
            }

            checkedCount++;
        }

        Write($"INFO decoders-off-cost: {checkedCount} decoder(s) checked");
        return null;
    }

    /// <summary>
    /// 3c receivers: add a second receiver, select it (the Radio section shows only its settings, the new stream is
    /// silent), then select the first again and remove the second. Puts back what it changed.
    /// </summary>
    private async Task<string?> ReceiversAsync()
    {
        ReceiversViewModel r = Main.Receivers;
        if (r.Items.Count != 1 || Main.SelectedVfo?.Name is not { } first)
        {
            return $"expected one selected receiver, found {r.Items.Count}";
        }

        string second = r.NextName();
        if (!await r.AddAsync().ConfigureAwait(true))
        {
            return "add: " + r.Error;
        }

        if (!await WaitFor(() => r.Items.Count == 2 && r.HasSeveral, TimeSpan.FromSeconds(5)).ConfigureAwait(true))
        {
            return $"{second} didn't appear in the receivers bar";
        }

        var sinkId = new SettingId("core", $"stream.{second}.sink");
        await WaitFor(() => c.Catalog.ValueOf(sinkId).ValueKind == System.Text.Json.JsonValueKind.String, TimeSpan.FromSeconds(5)).ConfigureAwait(true);
        System.Text.Json.JsonElement sink = c.Catalog.ValueOf(sinkId);
        Write($"INFO receivers: {second} plays to {sink}");
        if (cl.Mute && !(sink.ValueKind == System.Text.Json.JsonValueKind.String && sink.GetString() == "None"))
        {
            return $"--mute: {second} plays to {sink}, not None";
        }

        EngineResult sel = await r.SelectAsync(second).ConfigureAwait(true);
        if (!sel.Ok)
        {
            return $"select {second}: {sel.Status} {sel.Message}";
        }

        bool OnlyRows(string owner) => c.Panel.Sections.Where(s => s.Id == SectionIds.Radio).SelectMany(s => s.Groups)
            .SelectMany(g => g.Settings).Select(s => s.Id.Owner).ToList() is { Count: > 0 } owners && owners.All(o => o == owner);
        if (!await WaitFor(() => Main.SelectedVfo?.Name == second && c.Panel.SelectedRadio == second && OnlyRows(second), TimeSpan.FromSeconds(5)).ConfigureAwait(true))
        {
            return $"the Radio section didn't follow {second} (selected {Main.SelectedVfo?.Name}, panel {c.Panel.SelectedRadio})";
        }

        await r.SelectAsync(first).ConfigureAwait(true);
        if (!await r.RemoveAsync(second).ConfigureAwait(true))
        {
            return "remove: " + r.Error;
        }

        if (!await WaitFor(() => r.Items.Count == 1 && Main.SelectedVfo?.Name == first && OnlyRows(first), TimeSpan.FromSeconds(5)).ConfigureAwait(true))
        {
            return $"after removing {second}: {r.Items.Count} receivers, selected {Main.SelectedVfo?.Name}";
        }

        return null;
    }

    /// <summary>The pager decoder left on into the close path (the exit code proves the shutdown copes). Skipped without the fixture.</summary>
    private async Task<string?> DecodersCloseAsync()
    {
        if (!File.Exists(PagerFixture) || string.IsNullOrEmpty(cl.ConfigRoot))
        {
            Write("INFO decoders-close: skipped (fixture absent or no --config-root)");
            return null;
        }

        DecodersViewModel d = Main.Decoders;
        if (d.Card(PagerInstance) is not { } card)
        {
            return "the engine has no pager decoder";
        }

        if (Main.RunState != RunState.Running && (await StartRadioAsync().ConfigureAwait(true)) is { } notStarted)
        {
            return notStarted;
        }

        d.AcceptNoticeForSelfTest();
        return await d.TurnOnAsync(card).ConfigureAwait(true) ? null : $"the pager decoder didn't turn on: {card.Error}";
    }

    private const string RigctlOwner = "Rigctl Server";

    /// <summary>
    /// The rigctl server end to end on this computer only (Phase 3b Task 19): a free port, Turn on, a TcpClient to
    /// 127.0.0.1, "F 100000000" → RPRT 0 and the toolbar's frequency follows, "f" → 100000000, the card lists one
    /// program; then the client closes and the server, its port and the frequency go back.
    /// </summary>
    private async Task<string?> RigctlLoopbackAsync()
    {
        if (string.IsNullOrEmpty(cl.ConfigRoot))
        {
            // Security review I1: only ever in an isolated --config-root (it turns a server on).
            Write("INFO rigctl-loopback: skipped (no --config-root)");
            return null;
        }

        if (!c.Catalog.TryGet(new SettingId(RigctlOwner, "enabled"), out _))
        {
            return "the engine has no Rigctl Server";
        }

        string portBefore = c.Catalog.ValueOf(new SettingId(RigctlOwner, "port")).GetRawText();
        string enabledBefore = c.Catalog.ValueOf(new SettingId(RigctlOwner, "enabled")).GetRawText();
        string lanBefore = c.Catalog.ValueOf(new SettingId(RigctlOwner, "allowLan")).GetRawText();
        if (lanBefore == "true")
        {
            // Never listen for other computers in a self-test: this computer only while the step runs, then put back.
            EngineResult local = await c.Engine.SetValueAsync(RigctlOwner, "allowLan", "false").ConfigureAwait(true);
            if (!local.Ok)
            {
                return "couldn't keep the server on this computer: " + local.Message;
            }
        }

        if (enabledBefore == "true")
        {
            await c.Engine.SetValueAsync(RigctlOwner, "enabled", "false").ConfigureAwait(true); // its port can't change while on
        }
        double hzBefore = Main.TunedHz;
        int port;
        var probe = new System.Net.Sockets.TcpListener(System.Net.IPAddress.Loopback, 0);
        probe.Start();
        port = ((System.Net.IPEndPoint)probe.LocalEndpoint).Port;
        probe.Stop();
        if (port < 1024)
        {
            return $"no free port above 1023 (got {port})";
        }

        try
        {
            EngineResult setPort = await c.Engine.SetValueAsync(RigctlOwner, "port", port.ToString(System.Globalization.CultureInfo.InvariantCulture)).ConfigureAwait(true);
            EngineResult on = setPort.Ok ? await c.Engine.SetValueAsync(RigctlOwner, "enabled", "true").ConfigureAwait(true) : setPort;
            if (!on.Ok)
            {
                return $"the server didn't turn on: {on.Message}";
            }

            ConnectionToolViewModel? tool = Main.Connections.Tool(RigctlOwner);
            if (tool is null || !await WaitFor(() => tool.Address.Length > 0, TimeSpan.FromSeconds(5)).ConfigureAwait(true))
            {
                return $"the card shows no address (status \"{tool?.Status}\")";
            }

            if (!tool.Address.StartsWith("127.0.0.1:", StringComparison.Ordinal))
            {
                return $"it listens on {tool.Address}, not on this computer only";
            }

            using var client = new System.Net.Sockets.TcpClient();
            using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(10));
            await client.ConnectAsync(System.Net.IPAddress.Loopback, port, cts.Token).ConfigureAwait(true);
            System.Net.Sockets.NetworkStream s = client.GetStream();
            string tuned = await RigctlAsync(s, "F 100000000\n", cts.Token).ConfigureAwait(true);
            if (tuned != "RPRT 0")
            {
                return $"F 100000000 answered \"{tuned}\"";
            }

            if (!await WaitFor(() => Math.Abs(Main.TunedHz - 100_000_000) < 1, TimeSpan.FromSeconds(3)).ConfigureAwait(true))
            {
                return $"the toolbar shows {Main.TunedHz} Hz after F 100000000";
            }

            string f = await RigctlAsync(s, "f\n", cts.Token).ConfigureAwait(true);
            if (f != "100000000")
            {
                return $"f answered \"{f}\"";
            }

            if (!await WaitFor(() => tool.Connections.Count == 1, TimeSpan.FromSeconds(5)).ConfigureAwait(true))
            {
                return $"the card lists {tool.Connections.Count} programs (clients {tool.Clients})";
            }

            Write($"INFO rigctl-loopback {tool.Address}: {tool.Describe(tool.Connections[0])}");
            client.Close();
            return await WaitFor(() => tool.Clients == 0, TimeSpan.FromSeconds(5)).ConfigureAwait(true)
                ? null
                : "the program still shows after it closed";
        }
        catch (Exception e) when (e is System.Net.Sockets.SocketException or IOException or OperationCanceledException)
        {
            return $"talking to 127.0.0.1:{port} failed: {e.Message}";
        }
        finally
        {
            // Off first (the port and allowLan are refused while on), then the old port and allowLan, then on again if it was.
            await c.Engine.SetValueAsync(RigctlOwner, "enabled", "false").ConfigureAwait(true);
            await c.Engine.SetValueAsync(RigctlOwner, "port", portBefore).ConfigureAwait(true);
            if (lanBefore == "true")
            {
                await c.Engine.SetValueAsync(RigctlOwner, "allowLan", "true").ConfigureAwait(true);
            }

            if (enabledBefore == "true")
            {
                await c.Engine.SetValueAsync(RigctlOwner, "enabled", "true").ConfigureAwait(true);
            }

            await Main.TuneAsync(hzBefore).ConfigureAwait(true);
        }
    }

    /// <summary>Sends one rigctl command and reads its first reply line (without the newline).</summary>
    private static async Task<string> RigctlAsync(System.Net.Sockets.NetworkStream s, string command, CancellationToken ct)
    {
        byte[] bytes = System.Text.Encoding.ASCII.GetBytes(command);
        await s.WriteAsync(bytes, ct).ConfigureAwait(true);
        var line = new System.Text.StringBuilder();
        byte[] one = new byte[1];
        while (line.Length < 256)
        {
            int n = await s.ReadAsync(one, ct).ConfigureAwait(true);
            if (n <= 0 || one[0] == (byte)'\n')
            {
                break;
            }

            line.Append((char)one[0]);
        }

        return line.ToString().TrimEnd('\r');
    }

    /// <summary>Starts the radio on the File source (the --iq-file recording), stopping it first to switch source.</summary>
    private async Task<string?> StartRadioAsync()
    {
        if (Main.SelectedSource != "File")
        {
            if (Main.RunState == RunState.Running && Main.StartStopCommand.CanExecute(null))
            {
                Main.StartStopCommand.Execute(null);
                await WaitFor(() => Main.RunState != RunState.Running, TimeSpan.FromSeconds(5)).ConfigureAwait(true);
            }

            await Main.SelectSourceAsync("File").ConfigureAwait(true); // the --iq-file recording (the rtl-tcp steps leave another source)
        }

        if (Main.StartStopCommand.CanExecute(null))
        {
            Main.StartStopCommand.Execute(null);
        }

        return await WaitFor(() => Main.RunState == RunState.Running, TimeSpan.FromSeconds(10)).ConfigureAwait(true) ? null : "the radio didn't start";
    }

    /// <summary>Bookmarks the tuned frequency with a name, checks the toolbar names the station from it, then removes it.</summary>
    private async Task<string?> StationLabelAsync()
    {
        const string name = "Self-test station";
        if (!c.Store.Current.Display.StationNames)
        {
            Write("INFO station-label: skipped (Name stations from your lists is off)");
            return null;
        }

        // A frequency of its own (100 kHz up, on the snap grid), so no bookmark of the user's names it first.
        double back = Main.TunedHz;
        EngineResult tuned = await Main.TuneAsync(back + 100_000).ConfigureAwait(true);
        if (!tuned.Ok)
        {
            return $"couldn't tune for the check: {tuned.Message}";
        }

        var bm = new Shell.Waterfall.Bookmark(name, Main.TunedHz, null, "RAW", "Self-test labels"); // RAW: exact match only
        c.Bookmarks.Add(bm);
        try
        {
            if (!await WaitFor(() => Main.StationLabel == name || Main.StationLabelSource == Shell.Bookmarks.StationSource.Rds, TimeSpan.FromSeconds(3)).ConfigureAwait(true))
            {
                return $"the station label shows \"{Main.StationLabel}\" ({Main.StationLabelSource})";
            }

            if (Main.StationLabelSource == Shell.Bookmarks.StationSource.Rds)
            {
                return null; // a station's own RDS name wins; the bookmark is in its tooltip
            }

            if (c.Window is not MainWindow w)
            {
                return "no main window";
            }

            string shown = w.StationLabelText;
            return shown.Contains(name, StringComparison.Ordinal) ? null : $"the toolbar label reads \"{shown}\"";
        }
        finally
        {
            c.Bookmarks.DeleteList("Self-test labels");
            await Main.TuneAsync(back).ConfigureAwait(true);
        }
    }

    /// <summary>
    /// Opens Find FM stations, starts the sweep and closes the dialog within a second: the sweep ends within 5 s, the
    /// scanner is idle and the radio's mode is what it was (Task 14).
    /// </summary>
    private async Task<string?> FindStationsCancelAsync()
    {
        if (c.Window is not MainWindow w)
        {
            return "no main window";
        }

        string? vfo = Main.SelectedVfo?.Name;
        string modeBefore = vfo is null ? "" : c.Catalog.ValueOf(new SettingId(vfo, "mode")).GetRawText();
        Task shown = w.ShowFindStationsAsync();
        if (!await WaitFor(() => w.FindStations is not null, TimeSpan.FromSeconds(3)).ConfigureAwait(true))
        {
            return "the dialog didn't open";
        }

        FindStationsDialog dialog = w.FindStations!;
        dialog.StartForTest();
        await Task.Delay(1000).ConfigureAwait(true);
        var sw = System.Diagnostics.Stopwatch.StartNew();
        dialog.Hide(); // closing cancels the sweep
        Task running = dialog.Running;
        if (!await WaitFor(() => running.IsCompleted && shown.IsCompleted, TimeSpan.FromSeconds(5)).ConfigureAwait(true))
        {
            return $"the sweep didn't end within 5 s of closing ({sw.ElapsedMilliseconds} ms)";
        }

        bool idle = await WaitFor(() => c.Catalog.TelemetryOf(new SettingId("Scanner", "state")) is { ValueKind: System.Text.Json.JsonValueKind.String } s
            && s.GetString() == "idle", TimeSpan.FromSeconds(3)).ConfigureAwait(true);
        string modeAfter = vfo is null ? "" : c.Catalog.ValueOf(new SettingId(vfo, "mode")).GetRawText();
        Write($"INFO find-stations-cancel ended in {sw.ElapsedMilliseconds} ms; mode {modeBefore} -> {modeAfter}");
        if (!idle)
        {
            return $"the scanner is not idle after cancel ({c.Catalog.TelemetryOf(new SettingId("Scanner", "state")).GetRawText()})";
        }

        return await WaitFor(() => c.Catalog.ValueOf(new SettingId(vfo ?? "Radio", "mode")).GetRawText() == modeBefore, TimeSpan.FromSeconds(3)).ConfigureAwait(true)
            ? null
            : $"the radio's mode is {c.Catalog.ValueOf(new SettingId(vfo ?? "Radio", "mode")).GetRawText()}, was {modeBefore}";
    }

    /// <summary>Bookmarks the current frequency (one more in the list), then removes it again.</summary>
    private async Task<string?> BookmarkAsync()
    {
        BookmarksViewModel b = Main.Bookmarks;
        Shell.Waterfall.Bookmark[] before = [.. b.All];
        b.AddCurrentCommand.Execute(null);
        if (!await WaitFor(() => b.All.Count == before.Length + 1, TimeSpan.FromSeconds(2)).ConfigureAwait(true))
        {
            return $"adding the current frequency left {b.All.Count} bookmarks (had {before.Length})";
        }

        Shell.Waterfall.Bookmark added = b.All.First(x => !before.Contains(x));
        b.RemoveCommand.Execute(added);
        return await WaitFor(() => b.All.Count == before.Length && !b.All.Contains(added), TimeSpan.FromSeconds(2)).ConfigureAwait(true)
            ? null
            : $"removing {added.Name} left {b.All.Count} bookmarks";
    }

    /// <summary>
    /// Previews and applies the whole SDR++ folder through the import view-model (as the dialog does), then checks the
    /// wiring after it: AfterApply resynced the window (source and run state at once), and the display settings list the
    /// imported palette and band plan (the band-plan reload).
    /// </summary>
    private async Task<string?> ImportAsync(string folder)
    {
        ImportViewModel vm = c.Import;
        vm.Reset();
        vm.FolderPath = folder;
        await vm.PreviewCommand.ExecuteAsync(null).ConfigureAwait(true);
        if (vm.Plan is null)
        {
            return "the preview found nothing: " + (vm.FolderError ?? "no error");
        }

        if (c.Applier.AfterApply is null)
        {
            return "the import applier has no AfterApply: the window would not resync after an import";
        }

        string? source = vm.Plan.Source;
        if (source is null || source == Main.SelectedSource || Main.RunState != RunState.Running)
        {
            return $"the test folder must switch the source of a running radio (plan source {source ?? "none"}, now {Main.SelectedSource}, {Main.RunState})";
        }

        vm.IncludeRadio = vm.IncludeSource = vm.IncludeAudio = vm.IncludeDisplay = vm.IncludeBookmarks = vm.IncludeBandPlans = true;
        await vm.ApplyCommand.ExecuteAsync(null).ConfigureAwait(true);
        if (vm.Report is not { } r)
        {
            return "the import gave no report";
        }

        // AfterApply (MainViewModel.RefreshAfterImportAsync) runs before the apply returns. Only its resync brings the
        // main view-model's source and run state up to date at once: checked now, with no wait.
        if (Main.SelectedSource != source || Main.RunState != RunState.Stopped)
        {
            return $"right after the import the window shows source {Main.SelectedSource} and {Main.RunState}, not {source} and Stopped: AfterApply did not resync";
        }

        Write($"INFO import applied={r.Applied} skipped={r.Skipped}");
        foreach (string line in r.Lines)
        {
            Write("INFO import: " + OneLine(line));
        }

        if (r.Applied <= 0)
        {
            return "nothing was applied";
        }

        string? file = r.Lines.FirstOrDefault(l => l.Contains("source.File", StringComparison.Ordinal)
            || l.Contains("file_source", StringComparison.OrdinalIgnoreCase) || l.Contains("File/path", StringComparison.Ordinal));
        if (file is not null)
        {
            return "the report mentions a File setting: " + file;
        }

        bool Lists(string key, string value) =>
            c.Catalog.TryGet(new SettingId(AppDisplaySchema.Owner, key), out SettingDescriptor d) && d.Options.Any(o => o.Value == value);
        return await WaitFor(() => c.Bands.Names.Contains("MyPlan") && Lists("bandPlan", "MyPlan") && Lists("palette", "MyColors"), TimeSpan.FromSeconds(10)).ConfigureAwait(true)
            ? null
            : $"after the import the display settings don't list MyPlan/MyColors (band plans: {string.Join(", ", c.Bands.Names)})";
    }

    /// <summary>The imported palette is listed by the waterfall and saved as a file for the next start.</summary>
    private async Task<string?> PalettePersistAsync()
    {
        if (!c.Waterfall.PaletteNames.Contains("MyColors"))
        {
            return $"MyColors is not listed ({string.Join(", ", c.Waterfall.PaletteNames)})";
        }

        string dir = c.Paths.PalettesDir;
        bool saved = await Task.Run(() => Directory.Exists(dir) && Directory.GetFiles(dir, "*.json")
            .Any(f => new FileInfo(f).Length < (1 << 20) && File.ReadAllText(f).Contains("\"MyColors\"", StringComparison.Ordinal))).ConfigureAwait(true);
        return saved ? null : $"no .json file for MyColors in {dir}";
    }

    /// <summary>The selected palette and whether the waterfall lists it (a restart after an import checks it).</summary>
    private void WriteDisplayInfo()
    {
        string palette = c.Store.Current.Display.Palette;
        bool listed = c.Waterfall.PaletteNames.Contains(palette);
        Write($"INFO display palette={palette} listed={(listed ? "yes" : "no")}");
    }

    /// <summary>How the window looked when the self-test began: what <see cref="ScreenshotAsync"/> puts back.</summary>
    private sealed record StartLook(SizeInt32 ClientSize, SectionViewModel[] Order, (SectionViewModel Section, bool Open)[] Expanded);

    private StartLook RecordLook() =>
        new(c.Window.AppWindow.ClientSize, [.. c.Panel.Sections], [.. c.Panel.Sections.Select(s => (s, s.IsExpanded))]);

    /// <summary>
    /// <c>--screenshot</c>: puts the window back as it started (client size, section order and which sections are open,
    /// which the earlier steps changed), then captures it in Simple. When the file name contains <c>{tier}</c>, it captures
    /// Simple and then Advanced, with <c>{tier}</c> replaced by <c>simple</c> or <c>advanced</c>.
    /// </summary>
    private async Task<string?> ScreenshotAsync(string path, StartLook look)
    {
        if (c.Window.AppWindow.Presenter is OverlappedPresenter { State: not OverlappedPresenterState.Restored } p)
        {
            p.Restore();
        }

        c.Window.AppWindow.ResizeClient(look.ClientSize);
        for (int i = 0; i < look.Order.Length; i++)
        {
            int from = c.Panel.Sections.IndexOf(look.Order[i]);
            if (from >= 0 && from != i)
            {
                c.Panel.MoveSection(from, i);
            }
        }

        foreach ((SectionViewModel section, bool open) in look.Expanded)
        {
            section.IsExpanded = open;
        }

        bool both = path.Contains("{tier}", StringComparison.Ordinal);
        Tier[] tiers = both ? [Tier.Simple, Tier.Advanced] : [Tier.Simple];
        nint hwnd = WinRT.Interop.WindowNative.GetWindowHandle(c.Window);
        foreach (Tier t in tiers)
        {
            await Main.SetTierAsync(t).ConfigureAwait(true);
            if (!await WaitFor(() => Main.Tier == t, TimeSpan.FromSeconds(4)).ConfigureAwait(true))
            {
                return $"the tier stayed {Main.Tier}, not {t}";
            }

            // The panel lays out, and the waterfall draws a few seconds of history at the restored size.
            ulong from = Stats()?.FramesRendered ?? 0;
            await Task.Delay(TimeSpan.FromSeconds(8)).ConfigureAwait(true);
            if (!await FramesRiseAsync(from, TimeSpan.FromSeconds(5)).ConfigureAwait(true))
            {
                return "no new frames before the screenshot: " + Describe(Stats());
            }

            string file = both ? path.Replace("{tier}", t == Tier.Advanced ? "advanced" : "simple", StringComparison.Ordinal) : path;
            (int w, int h) = await Task.Run(() => WindowCapture.SavePngAsync(hwnd, file)).ConfigureAwait(true);
            Write($"INFO screenshot {t} {w}x{h} -> {file} ({Describe(Stats())})");
        }

        return null;
    }

    private async Task<string?> ErrorPageAsync() =>
        await WaitFor(() => c.Window.Content is StartupErrorPage, TimeSpan.FromSeconds(8)).ConfigureAwait(true)
            ? null
            : $"the window shows {c.Window.Content?.GetType().Name ?? "nothing"}";

    /// <summary>
    /// A requested tune tip shows at the waterfall and is seen once shown. Puts back the seen tips and whether tips were
    /// enabled (off under the self-test's implied --skip-onboarding, R39).
    /// </summary>
    private async Task<string?> TipsAsync()
    {
        if (c.Window is not MainWindow w)
        {
            return "no main window";
        }

        OnboardingHost host = w.Onboarding;
        Shell.Onboarding.TipScheduler tips = c.Tips;
        bool wasEnabled = tips.Enabled;
        string[] seenBefore = [.. c.Store.Current.TipsSeen];
        try
        {
            tips.Enabled = true;
            tips.ForgetLastTipForTest();
            c.Store.Update(a => a.TipsSeen.Remove(Shell.Onboarding.TipIds.Tune));
            tips.Request(Shell.Onboarding.TipIds.Tune);
            if (!await WaitFor(() => host.IsOpen && host.Current?.Id == Shell.Onboarding.TipIds.Tune && ReferenceEquals(host.CurrentTarget, w.WaterfallView), IoWait).ConfigureAwait(true))
            {
                return $"the tune tip is {(host.IsOpen ? "open at " + host.CurrentTarget?.GetType().Name : "not open")} (blocked: {host.IsBlocked()})";
            }

            // On screen: the tip's popup opens (a layout pass after IsOpen).
            int popups = 0;
            bool shown = await WaitFor(() => (popups = w.Content?.XamlRoot is { } xr ? Microsoft.UI.Xaml.Media.VisualTreeHelper.GetOpenPopupsForXamlRoot(xr).Count : 0) > 0, IoWait)
                .ConfigureAwait(true);
            Write($"INFO tips: '{OneLine(host.CurrentText ?? "")}' popups={popups}");
            if (!shown)
            {
                return "the tune tip's popup never opened";
            }
            host.Close();
            if (!await WaitFor(() => host.Current is null && !host.IsOpen, IoWait).ConfigureAwait(true))
            {
                return "the tune tip didn't close";
            }

            return c.Store.Current.TipsSeen.Contains(Shell.Onboarding.TipIds.Tune) ? null : "the tune tip isn't marked seen";
        }
        finally
        {
            host.Close();
            tips.Enabled = wasEnabled;
            tips.ForgetLastTipForTest();
            RestoreTipsSeen(seenBefore);
        }
    }

    /// <summary>
    /// With the side panel closed, the bandwidth tip falls back to the side-panel button with the "In the settings panel"
    /// prefix (P4). Puts back the panel, the seen tips and whether tips were enabled (R39).
    /// </summary>
    private async Task<string?> TipFallbackAsync()
    {
        if (c.Window is not MainWindow w)
        {
            return "no main window";
        }

        OnboardingHost host = w.Onboarding;
        Shell.Onboarding.TipScheduler tips = c.Tips;
        bool wasEnabled = tips.Enabled;
        bool panelOpen = c.Store.Current.SidePanelOpen;
        string[] seenBefore = [.. c.Store.Current.TipsSeen];
        string prefix = c.HelpPack.Text(Shell.Help.HelpKeys.TipFallbackPrefix);
        try
        {
            w.SetSidePanelOpen(false);
            tips.Enabled = true;
            tips.ForgetLastTipForTest();
            c.Store.Update(a => a.TipsSeen.Remove(Shell.Onboarding.TipIds.Bandwidth));
            tips.Request(Shell.Onboarding.TipIds.Bandwidth);
            if (!await WaitFor(() => host.IsOpen && host.Current is { Id: Shell.Onboarding.TipIds.Bandwidth, Fallback: true }, IoWait).ConfigureAwait(true))
            {
                return $"the bandwidth tip is {(host.IsOpen ? $"open at {host.Current?.Target}" : "not open")} (blocked: {host.IsBlocked()})";
            }

            if (!ReferenceEquals(host.CurrentTarget, w.SidePanelToggleButton) || host.Current?.Target != Shell.Onboarding.TipTargets.SidePanelToggle)
            {
                return $"the fallback tip points at {host.Current?.Target} ({host.CurrentTarget?.GetType().Name})";
            }

            string text = host.CurrentText ?? "";
            Write($"INFO tip-fallback: '{OneLine(text)}'");
            if (!text.StartsWith(prefix, StringComparison.Ordinal))
            {
                return $"the fallback tip says '{text}', not starting with '{prefix}'";
            }

            host.Close();
            return await WaitFor(() => host.Current is null, IoWait).ConfigureAwait(true) ? null : "the fallback tip didn't close";
        }
        finally
        {
            host.Close();
            tips.Enabled = wasEnabled;
            tips.ForgetLastTipForTest();
            w.SetSidePanelOpen(panelOpen);
            RestoreTipsSeen(seenBefore);
        }
    }

    private void RestoreTipsSeen(string[] seen) => c.Store.Update(a =>
    {
        a.TipsSeen.Clear();
        a.TipsSeen.AddRange(seen);
    });

    /// <summary>Clipping coaching reaches the status bar with the spec's words (coaching changes no setting).</summary>
    private async Task<string?> CoachAsync()
    {
        string want = c.HelpPack.Text(Shell.Help.HelpKeys.CoachOverload);
        int sent = c.SettingsSent.Count;

        // Coaching never speaks over a warning: an earlier step's (preset-apply's "couldn't tune") is cleared first.
        if (Main.Status.MessagePriority > StatusPriority.Coaching && Main.Status.Message is { } earlier)
        {
            Main.Status.ClearMessage(earlier);
        }

        if (!await WaitFor(() => Main.Status.MessagePriority <= StatusPriority.Coaching, IoWait).ConfigureAwait(true))
        {
            return $"a {Main.Status.MessagePriority} message stays in the status bar: '{Main.Status.Message}'";
        }

        c.Coach.SimulateOverloadForTest();
        try
        {
            if (!await WaitFor(() => Main.Status.Message == want, IoWait).ConfigureAwait(true))
            {
                return $"the status bar says '{Main.Status.Message ?? "nothing"}', not '{want}'";
            }

            return c.SettingsSent.Count == sent ? null : $"coaching sent {string.Join(", ", c.SettingsSent.Skip(sent))}";
        }
        finally
        {
            Main.Status.ClearMessage(want);
        }
    }

    /// <summary>
    /// One dialog at a time (R33): with About open through the gate, the import asks to open and returns at once, and no
    /// second dialog appears. Then About closes.
    /// </summary>
    private async Task<string?> DialogGateAsync()
    {
        if (c.Window is not MainWindow w || w.Content?.XamlRoot is not { } root)
        {
            return "no main window";
        }

        if (w.ShowAboutForTest() is not { } about)
        {
            return $"About didn't open (a dialog was open already: {DialogGate.IsOpen})";
        }

        try
        {
            if (!await WaitFor(() => DialogGate.IsOpen && Dialogs(root) == 1, IoWait).ConfigureAwait(true))
            {
                return $"About isn't showing (gate open: {DialogGate.IsOpen}, dialogs {Dialogs(root)})";
            }

            if (c.ShowImport is not { } import)
            {
                return "the import isn't hooked up";
            }

            Task asked = import();
            if (await Task.WhenAny(asked, Task.Delay(IoWait)).ConfigureAwait(true) != asked)
            {
                return "the import didn't return while About was open";
            }

            await asked.ConfigureAwait(true);
            await Task.Delay(TimeSpan.FromMilliseconds(300)).ConfigureAwait(true);
            int n = Dialogs(root);
            Write($"INFO dialog-gate dialogs={n}");
            if (!DialogGate.IsOpen || n != 1)
            {
                return $"after the import asked to open: gate open {DialogGate.IsOpen}, {n} dialog(s) showing";
            }
        }
        finally
        {
            about.Hide();
        }

        return await WaitFor(() => !DialogGate.IsOpen && Dialogs(root) == 0, IoWait).ConfigureAwait(true)
            ? null
            : $"About didn't close (gate open: {DialogGate.IsOpen}, dialogs {Dialogs(root)})";
    }

    /// <summary>How many dialogs are showing in the window.</summary>
    private static int Dialogs(XamlRoot root) =>
        Microsoft.UI.Xaml.Media.VisualTreeHelper.GetOpenPopupsForXamlRoot(root).Count(p => p.Child is ContentDialog);

    /// <summary>
    /// The first-run wizard opened explicitly: Next to the radio page (the real probe finishes in some state), Next,
    /// FM broadcast, Finish. Then the first run is complete, the source is unchanged when no RTL-SDR is ready, and the tune
    /// tip is asked for. A ready RTL-SDR (a developer's PC) takes the rtl_tcp choice instead, so the run never opens the
    /// dongle. Puts back the first-run flag, the tips, the radio, the band plan, the last preset and the source (R39).
    /// </summary>
    private async Task<string?> WizardAsync()
    {
        if (c.Window is not MainWindow w)
        {
            return "no main window";
        }

        string? radio = Main.SelectedVfo?.Name ?? Main.Sync.RadioInstances.Order(StringComparer.Ordinal).FirstOrDefault();
        if (radio is null)
        {
            return "no radio";
        }

        OnboardingHost host = w.Onboarding;
        Shell.Onboarding.TipScheduler tips = c.Tips;
        bool firstRunBefore = c.Store.Current.FirstRunCompleted;
        bool tipsEnabled = tips.Enabled;
        string[] seenBefore = [.. c.Store.Current.TipsSeen];
        string? sourceBefore = Main.SelectedSource;
        RunState runBefore = Main.RunState;
        Dictionary<string, string> radioBefore = RadioValues(radio);
        string bandPlan = c.Store.Current.Display.BandPlan;
        string? lastPreset = c.Store.Current.LastPreset;
        // The rtl_tcp path's Finish reveals the host row: it opens the side panel and expands its section (R39: put back).
        bool panelOpen = c.Store.Current.SidePanelOpen;
        (SectionViewModel Section, bool Open)[] sections = [.. c.Panel.Sections.Select(s => (s, s.IsExpanded))];
        string? problem = null;
        try
        {
            // The self-test implies --skip-onboarding: tips on while the wizard opens, so they come back when it closes
            // and the tune tip Finish asks for can show (put back below).
            tips.Enabled = true;
            if (w.ShowWizard() is not { } view)
            {
                return "the wizard didn't open";
            }

            FirstRunWizardViewModel vm = view.ViewModel;
            int sentBefore = c.SettingsSent.Count; // nothing is sent before Finish (P7)
            await vm.NextCommand.ExecuteAsync(null).ConfigureAwait(true);
            if (!await WaitFor(() => vm.Step == WizardStep.Radio && vm.Finding != RadioFinding.Looking, IoWait).ConfigureAwait(true))
            {
                return $"the radio page is at {vm.Step}, finding {vm.Finding}";
            }

            RadioFinding found = vm.Finding;
            Write($"INFO wizard radio: {found} ('{vm.FindingText}')");
            if (found == RadioFinding.Ready)
            {
                await vm.UseNetworkCommand.ExecuteAsync(null).ConfigureAwait(true);
            }

            await vm.NextCommand.ExecuteAsync(null).ConfigureAwait(true);
            if (vm.Step != WizardStep.Listen || vm.Choices.FirstOrDefault(p => p.Id == "fm-broadcast") is not { } fm)
            {
                return $"after the radio page the wizard is at {vm.Step} with choices {string.Join(",", vm.Choices.Select(p => p.Id))}";
            }

            vm.Chosen = fm;
            await vm.NextCommand.ExecuteAsync(null).ConfigureAwait(true);
            if (vm.Step != WizardStep.Ready)
            {
                return $"the wizard is at {vm.Step}, not Ready";
            }

            // Back and forward again, as a user who looks back does: still nothing sent.
            await vm.BackCommand.ExecuteAsync(null).ConfigureAwait(true);
            await vm.NextCommand.ExecuteAsync(null).ConfigureAwait(true);
            await Task.Delay(TimeSpan.FromMilliseconds(200)).ConfigureAwait(true); // a control that would echo has had its turn
            if (vm.Step != WizardStep.Ready)
            {
                return $"after Back and Next the wizard is at {vm.Step}, not Ready";
            }

            if (c.SettingsSent.Count != sentBefore)
            {
                return $"the wizard sent {string.Join(", ", c.SettingsSent.Skip(sentBefore))} before Finish";
            }

            tips.ForgetLastTipForTest();
            c.Store.Update(a => a.TipsSeen.Remove(Shell.Onboarding.TipIds.Tune));
            await vm.FinishCommand.ExecuteAsync(null).ConfigureAwait(true);

            if (w.Wizard is not null || !c.Store.Current.FirstRunCompleted)
            {
                problem = $"after Finish the wizard is {(w.Wizard is null ? "closed" : "open")} and the first run {(c.Store.Current.FirstRunCompleted ? "complete" : "not complete")}";
            }
            else if (found is RadioFinding.NotFound or RadioFinding.NeedsDriver && (Main.SelectedSource != sourceBefore || Main.RunState != runBefore))
            {
                problem = $"with no ready RTL-SDR the wizard changed the radio: source {Main.SelectedSource} (was {sourceBefore}), {Main.RunState} (was {runBefore})";
            }
            else if (!await WaitFor(() => host.Current?.Id == Shell.Onboarding.TipIds.Tune, IoWait).ConfigureAwait(true))
            {
                problem = $"the tune tip wasn't asked for (tip: {host.Current?.Id ?? "none"}, blocked {host.IsBlocked()}, enabled {tips.Enabled})";
            }
            else
            {
                Write($"INFO wizard: finished, source {Main.SelectedSource}, {Main.RunState}, last preset {c.Store.Current.LastPreset ?? "none"}");
            }
        }
        finally
        {
            if (w.Wizard is { } still)
            {
                await still.ViewModel.SkipCommand.ExecuteAsync(null).ConfigureAwait(true); // closes it
            }

            host.Close();
            tips.Enabled = tipsEnabled;
            tips.ForgetLastTipForTest();
            RestoreTipsSeen(seenBefore);
            c.Store.Update(a => a.FirstRunCompleted = firstRunBefore);
            foreach ((SectionViewModel section, bool open) in sections)
            {
                section.IsExpanded = open;
            }

            w.SetSidePanelOpen(panelOpen);
            problem ??= await RestoreSourceAsync(sourceBefore, runBefore == RunState.Running, null).ConfigureAwait(true);
            string? restore = await RestoreRadioAsync(radio, radioBefore, bandPlan, lastPreset).ConfigureAwait(true);
            problem ??= restore;
        }

        return problem;
    }

    private static readonly string[] RadioKeys = ["mode", "bandwidth", "snapInterval", "deemphasis"];

    private Dictionary<string, string> RadioValues(string radio) =>
        RadioKeys
            .Select(k => (k, v: c.Catalog.ValueOf(new SettingId(radio, k))))
            .Where(x => x.v.ValueKind is not (System.Text.Json.JsonValueKind.Undefined or System.Text.Json.JsonValueKind.Null))
            .ToDictionary(x => x.k, x => x.v.GetRawText());

    /// <summary>
    /// The driver dialog on the real probe: Install driver is enabled only when a dongle needs a driver (on CI there is
    /// none), and nothing was launched (the self-test's launch is a stand-in anyway). Then it closes.
    /// </summary>
    private async Task<string?> DriverDialogAsync()
    {
        if (c.Window is not MainWindow w)
        {
            return "no main window";
        }

        int launches = c.Installer.LaunchCount;
        if (w.ShowDriverDialogForTest() is not { } dialog)
        {
            return $"the driver dialog didn't open (a dialog was open: {DialogGate.IsOpen})";
        }

        try
        {
            if (!await WaitFor(() => DialogGate.IsOpen && dialog.IsLoaded && c.DriverSetup.State != DriverState.Checking, IoWait).ConfigureAwait(true))
            {
                return $"the dialog is {(DialogGate.IsOpen ? "open" : "not open")}, the driver page {c.DriverSetup.State}";
            }

            await Task.Delay(TimeSpan.FromMilliseconds(300)).ConfigureAwait(true); // the probe on open may still land
            DriverState state = c.DriverSetup.State;
            bool enabled = dialog.SetupView.InstallDriverButton.IsEnabled;
            Write($"INFO driver-dialog state={state} install={(enabled ? "enabled" : "disabled")} helper={(c.Installer.IsAvailable ? "present" : "missing")} launches={c.Installer.LaunchCount}");
            if (enabled != (state == DriverState.NeedsDriver))
            {
                return $"Install driver is {(enabled ? "enabled" : "disabled")} with the page {state}";
            }

            if (c.Installer.LaunchCount != launches || launches != 0)
            {
                return $"the installer was launched {c.Installer.LaunchCount} time(s) without a click";
            }

            // A stray Enter must never start the UAC prompt: the focus starts on Close, never on Install driver. (A window
            // that isn't in the foreground, as under a test runner, may hold no focus at all; that is fine too.)
            await Task.Delay(TimeSpan.FromMilliseconds(200)).ConfigureAwait(true); // the dialog's own initial focus and ours have landed
            Write($"INFO driver-dialog focus: Close {dialog.CloseButtonPart?.FocusState}, Install driver {dialog.SetupView.InstallDriverButton.FocusState}");
            if (dialog.SetupView.InstallDriverButton.FocusState != FocusState.Unfocused)
            {
                return $"Install driver has the focus ({dialog.SetupView.InstallDriverButton.FocusState}): a stray Enter would start the UAC prompt";
            }
        }
        finally
        {
            dialog.Hide();
        }

        return await WaitFor(() => !DialogGate.IsOpen, IoWait).ConfigureAwait(true) ? null : "the driver dialog didn't close";
    }

    private const string RtlTcp = "RTL-TCP";
    private const string RtlTcpOwner = "source.RTL-TCP";

    /// <summary>
    /// rtl_tcp against an in-process server on 127.0.0.1 (an RTL0 greeting for an R820T with 29 gains, then noise): the
    /// RTL-TCP source starts and the waterfall gets frames. Puts back the host, the port, the source and the run state.
    /// </summary>
    private async Task<string?> RtlTcpAsync()
    {
        string? sourceBefore = Main.SelectedSource;
        bool wasRunning = Main.RunState == RunState.Running;
        (string Host, string Port) endpoint = (RtlTcpValue("host"), RtlTcpValue("port"));
        using var server = new System.Net.Sockets.TcpListener(System.Net.IPAddress.Loopback, 0);
        using var stop = new CancellationTokenSource();
        server.Start();
        int port = ((System.Net.IPEndPoint)server.LocalEndpoint).Port;
        Task serving = Task.Run(() => ServeRtlTcpAsync(server, stop.Token));
        string? problem = null;
        try
        {
            problem = await UseRtlTcpAsync(port).ConfigureAwait(true);
            if (problem is null)
            {
                ulong from = Stats()?.FftFramesIngested ?? 0;
                await Main.StartStopCommand.ExecuteAsync(null).ConfigureAwait(true);
                if (!await WaitFor(() => Main.RunState == RunState.Running, IoWait).ConfigureAwait(true))
                {
                    problem = $"RTL-TCP is {Main.RunState}: {string.Join(" | ", Main.Notifications.Visible.Select(n => n.Message))}";
                }
                else if (!await WaitFor(() => Stats() is { } s && s.FftFramesIngested > from + 5, IoWait).ConfigureAwait(true))
                {
                    problem = "no waterfall frames from rtl_tcp: " + Describe(Stats());
                }
                else
                {
                    Write($"INFO rtl-tcp port {port}: {Describe(Stats())}");
                }
            }
        }
        finally
        {
            string? restore = await RestoreSourceAsync(sourceBefore, wasRunning, endpoint).ConfigureAwait(true);
            problem ??= restore;
            await stop.CancelAsync().ConfigureAwait(true);
            server.Stop();
            await Task.WhenAny(serving, Task.Delay(TimeSpan.FromSeconds(5))).ConfigureAwait(true);
        }

        return problem;
    }

    /// <summary>
    /// rtl_tcp at a port where nothing listens: Start fails with the plain "nothing is listening" sentence. Puts back
    /// the host, the port, the source and the run state, and dismisses the notification.
    /// </summary>
    private async Task<string?> RtlTcpRefusedAsync()
    {
        string? sourceBefore = Main.SelectedSource;
        bool wasRunning = Main.RunState == RunState.Running;
        (string Host, string Port) endpoint = (RtlTcpValue("host"), RtlTcpValue("port"));
        int port;
        using (var probe = new System.Net.Sockets.TcpListener(System.Net.IPAddress.Loopback, 0))
        {
            probe.Start();
            port = ((System.Net.IPEndPoint)probe.LocalEndpoint).Port;
            probe.Stop(); // closed again: nothing listens there now
        }

        string? problem;
        try
        {
            problem = await UseRtlTcpAsync(port).ConfigureAwait(true);
            if (problem is null)
            {
                await Main.StartStopCommand.ExecuteAsync(null).ConfigureAwait(true);
                ShellNotification? failed = null;
                if (!await WaitFor(() => (failed = Main.Notifications.Visible.FirstOrDefault(n => n.Id == "start-failed")) is not null && Main.RunState == RunState.Stopped, IoWait)
                    .ConfigureAwait(true))
                {
                    problem = $"no start-failed notification (run state {Main.RunState})";
                }
                else if (!failed!.Message.Contains("nothing is listening", StringComparison.Ordinal))
                {
                    problem = $"the start failure says '{failed.Message}'";
                }
                else
                {
                    Write($"INFO rtl-tcp-refused: '{OneLine(failed.Message)}'");
                }
            }
        }
        finally
        {
            Main.Notifications.Dismiss("start-failed");
        }

        return await RestoreSourceAsync(sourceBefore, wasRunning, endpoint).ConfigureAwait(true) is { } restore ? problem ?? restore : problem;
    }

    /// <summary>
    /// The RTL-TCP source's <paramref name="key"/> as JSON, or "" when there is no RTL-TCP source or no such setting yet
    /// (an engine without it: <see cref="UseRtlTcpAsync"/> then reports the missing source, and nothing is put back).
    /// </summary>
    private string RtlTcpValue(string key)
    {
        if (!Main.Sources.Contains(RtlTcp))
        {
            return "";
        }

        System.Text.Json.JsonElement v = c.Catalog.ValueOf(new SettingId(RtlTcpOwner, key));
        return v.ValueKind == System.Text.Json.JsonValueKind.Undefined ? "" : v.GetRawText();
    }

    /// <summary>Stops the radio, selects RTL-TCP and points it at 127.0.0.1:<paramref name="port"/>; null when done.</summary>
    private async Task<string?> UseRtlTcpAsync(int port)
    {
        if (!Main.Sources.Contains(RtlTcp))
        {
            return $"no RTL-TCP source (have {string.Join(", ", Main.Sources)})";
        }

        if (Main.RunState == RunState.Running)
        {
            await Main.StartStopCommand.ExecuteAsync(null).ConfigureAwait(true);
            if (!await WaitFor(() => Main.RunState == RunState.Stopped, IoWait).ConfigureAwait(true))
            {
                return $"the radio didn't stop ({Main.RunState})";
            }
        }

        await Main.SelectSourceAsync(RtlTcp).ConfigureAwait(true);
        if (!await WaitFor(() => Main.SelectedSource == RtlTcp, IoWait).ConfigureAwait(true))
        {
            return $"the source is {Main.SelectedSource}, not RTL-TCP";
        }

        EngineResult host = await c.Engine.SetValueAsync(RtlTcpOwner, "host", "\"127.0.0.1\"").ConfigureAwait(true);
        EngineResult p = await c.Engine.SetValueAsync(RtlTcpOwner, "port", port.ToString(System.Globalization.CultureInfo.InvariantCulture)).ConfigureAwait(true);
        return host.Ok && p.Ok ? null : $"setting the endpoint: host {host.Status} {host.Message}, port {p.Status} {p.Message}";
    }

    /// <summary>Stops the radio, puts back the rtl_tcp endpoint (when given) and the source, and starts again if it ran before.</summary>
    private async Task<string?> RestoreSourceAsync(string? source, bool wasRunning, (string Host, string Port)? endpoint)
    {
        var problems = new List<string>();
        if (Main.RunState != RunState.Stopped && (Main.SelectedSource != source || !wasRunning))
        {
            await Main.StartStopCommand.ExecuteAsync(null).ConfigureAwait(true);
            await WaitFor(() => Main.RunState == RunState.Stopped, IoWait).ConfigureAwait(true);
        }

        if (endpoint is { } e)
        {
            foreach ((string key, string json) in new[] { ("host", e.Host), ("port", e.Port) })
            {
                if (json.Length > 0 && RtlTcpValue(key) != json)
                {
                    EngineResult r = await c.Engine.SetValueAsync(RtlTcpOwner, key, json).ConfigureAwait(true);
                    if (!r.Ok)
                    {
                        problems.Add($"rtl_tcp {key}: {r.Status} {r.Message}");
                    }
                }
            }
        }

        if (source is not null && Main.SelectedSource != source)
        {
            await Main.SelectSourceAsync(source).ConfigureAwait(true);
            if (!await WaitFor(() => Main.SelectedSource == source, IoWait).ConfigureAwait(true))
            {
                problems.Add($"the source stayed {Main.SelectedSource}, not {source}");
            }
        }

        if (wasRunning && Main.RunState == RunState.Stopped)
        {
            await Main.StartStopCommand.ExecuteAsync(null).ConfigureAwait(true);
            if (!await WaitFor(() => Main.RunState == RunState.Running, IoWait).ConfigureAwait(true))
            {
                problems.Add($"{source} didn't start again ({Main.RunState})");
            }
        }

        return problems.Count == 0 ? null : "restoring: " + string.Join("; ", problems);
    }

    /// <summary>A minimal rtl_tcp server: the 12-byte greeting (RTL0, tuner 5 = R820T, 29 gains), then u8 I/Q noise until stopped.</summary>
    private static async Task ServeRtlTcpAsync(System.Net.Sockets.TcpListener server, CancellationToken ct)
    {
        try
        {
            using System.Net.Sockets.TcpClient client = await server.AcceptTcpClientAsync(ct).ConfigureAwait(false);
            using System.Net.Sockets.NetworkStream s = client.GetStream();
            byte[] hello = [(byte)'R', (byte)'T', (byte)'L', (byte)'0', 0, 0, 0, 5, 0, 0, 0, 29];
            await s.WriteAsync(hello, ct).ConfigureAwait(false);
            var noise = new byte[16384];
            var rng = new Random(0x2E5DA7);
            while (!ct.IsCancellationRequested)
            {
                rng.NextBytes(noise);
                await s.WriteAsync(noise, ct).ConfigureAwait(false);
                await Task.Delay(8, ct).ConfigureAwait(false); // about 2 MB/s: the 1.024 MS/s default
            }
        }
        catch (Exception e) when (e is OperationCanceledException or IOException or System.Net.Sockets.SocketException or ObjectDisposedException)
        {
            // The step ended or the client went away.
        }
    }

    /// <summary>
    /// Leaves tip work due as the window closes: a queued request that opens the tip and a 50 ms timer that touches it.
    /// Both must leave the closed window alone; the process exit code (0) is the proof.
    /// </summary>
    private Task<string?> CloseWithPendingTip()
    {
        if (c.Window is not MainWindow w)
        {
            return Task.FromResult<string?>("no main window");
        }

        w.Onboarding.QueueUiWorkForCloseTest(w.DispatcherQueue);
        Write("INFO tip work due at close: 2");
        return Task.FromResult<string?>(null);
    }

    /// <summary>Opens the wizard and moves to its radio page (which polls the radio every 2 s and queues its focus work), and leaves it open.</summary>
    private async Task<string?> WizardOpenAtCloseAsync()
    {
        if (c.Window is not MainWindow w)
        {
            return "no main window";
        }

        if (w.ShowWizard() is not { } view)
        {
            return "the wizard didn't open";
        }

        await view.ViewModel.NextCommand.ExecuteAsync(null).ConfigureAwait(true);
        Write($"INFO wizard left open at close on {view.ViewModel.Step} ({view.ViewModel.Finding})");
        return view.ViewModel.Step == WizardStep.Radio ? null : $"the wizard is at {view.ViewModel.Step}, not Radio";
    }

    private async Task<string?> ShutdownAsync()
    {
        EngineResult r = await c.ShutdownAsync().ConfigureAwait(true);
        return r.Ok ? null : $"{r.Status} {r.Message}";
    }

    /// <summary>
    /// Leaves UI work due as the window closes, as a user who steps the frequency and closes the window straight away
    /// does: frequency boxes whose pending-edit timers fire over the first 160 ms after the close. The window closes with
    /// no dispatcher turn in between, and WinUI tears the window's XAML down a few tens of ms later while the dispatcher
    /// still runs, so some of these ticks come after that. They must not touch the window then (the exit crash
    /// 0xC000027B, which the process exit code shows).
    /// </summary>
    private void QueueUiWorkForClose()
    {
        int[] dueMs = [0, 5, 10, 20, 30, 40, 60, 80, 120, 160];
        foreach (int ms in dueMs)
        {
            var box = new FrequencyBox { IsToolbar = true, Value = 100_000_000 };
            box.StepForTest(1, 1_000);
            box.ExpirePendingForTest(TimeSpan.FromMilliseconds(ms));
        }

        Write($"INFO pending edits due at close: {dueMs.Length}");
    }

    /// <summary>The runner's own deadline (a timer thread): record it and end the process with code 2.</summary>
    private void OnDeadline()
    {
        lock (gate)
        {
            if (finished)
            {
                return;
            }

            finished = true;
            WriteLocked(c.Startup.IsCompleted
                ? $"FAIL deadline: the self-test did not finish within {cl.SelfTestSeconds} s"
                : $"FAIL startup: ZeeSDR did not finish starting within the {cl.SelfTestSeconds} s self-test deadline");
            WriteLocked("self-test: FAIL");
        }

        c.Log.Error("self-test deadline passed; terminating");
        ProcessExit.Terminate(ExitDeadline);
    }

    private void Write(string line)
    {
        lock (gate)
        {
            WriteLocked(line);
        }
    }

    private void WriteLocked(string line)
    {
        if (finished && !line.StartsWith("self-test:", StringComparison.Ordinal) && !line.StartsWith("FAIL deadline", StringComparison.Ordinal) && !line.StartsWith("FAIL startup", StringComparison.Ordinal))
        {
            return; // the deadline has already written the result
        }

        c.Log.Info("self-test: " + line);
        if (cl.SelfTestOut is not { } path)
        {
            return;
        }

        try
        {
            File.AppendAllText(path, line + Environment.NewLine, Utf8);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException)
        {
            c.Log.Error("self-test: can't write " + path + ": " + e.Message);
        }
    }
}
