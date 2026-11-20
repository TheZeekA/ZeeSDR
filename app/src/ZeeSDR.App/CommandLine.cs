// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Security.Cryptography;
using System.Text;

namespace ZeeSDR.App;

/// <summary>
/// The command line. Pure (the test project compiles this file in). Every problem becomes a line in <see cref="Errors"/>,
/// which the startup error page shows; parsing goes on after an error, so the other flags (for example
/// <c>--self-test</c>) still apply. A flag's value follows it (<c>--adapter warp</c>) or an equals sign
/// (<c>--adapter=warp</c>).
/// </summary>
public sealed class CommandLine
{
    /// <summary>The longest self-test run, in seconds.</summary>
    public const int MaxSelfTestSeconds = 600;

    private readonly List<string> errors = [];

    private CommandLine()
    {
    }

    /// <summary><c>--config-root &lt;dir&gt;</c>: replaces <c>%APPDATA%\ZeeSDR</c> (tests, portable use). Null when not given.</summary>
    public string? ConfigRoot { get; private set; }

    /// <summary><c>--adapter</c>: <c>"default"</c>, <c>"warp"</c> or a non-negative adapter index, as text.</summary>
    public string Adapter { get; private set; } = "default";

    /// <summary><c>--source &lt;name&gt;</c>: the source to select at startup.</summary>
    public string? Source { get; private set; }

    /// <summary><c>--iq-file &lt;path&gt;</c>: a recording to open with the File source.</summary>
    public string? IqFile { get; private set; }

    /// <summary><c>--self-test &lt;seconds&gt;</c> (0..600): run the self-test with this deadline. 0 = no self-test.</summary>
    public int SelfTestSeconds { get; private set; }

    /// <summary><c>--self-test-out &lt;file&gt;</c>: where the self-test writes its lines.</summary>
    public string? SelfTestOut { get; private set; }

    /// <summary><c>--self-test-import &lt;folder&gt;</c>: an SDR++ folder the self-test imports (steps <c>import</c> and <c>palette-persist</c>).</summary>
    public string? SelfTestImport { get; private set; }

    /// <summary>
    /// <c>--screenshot &lt;file&gt;</c> (debug, with <c>--self-test</c>): at the end of the self-test steps, before
    /// shutdown, the window is captured to this PNG, back in the tier it started with.
    /// </summary>
    public string? Screenshot { get; private set; }

    /// <summary><c>--simulate-engine-failure</c> (test only): startup fails as if the engine DLL were missing.</summary>
    public bool SimulateEngineFailure { get; private set; }

    /// <summary>
    /// <c>--mute</c> (test only; no test may make sound): every stream starts on the "None" sink, muted, from before the
    /// engine starts, is kept silent while the app runs, and gets its saved sink back at shutdown (never persisted).
    /// </summary>
    public bool Mute { get; private set; }

    /// <summary>
    /// <c>--skip-onboarding</c> (test only): no first-run wizard and no TeachingTips (coaching still runs, plan P1).
    /// <c>--self-test</c> implies it; its onboarding steps open the wizard and the tips explicitly.
    /// </summary>
    public bool SkipOnboarding => skipOnboarding || SelfTestSeconds > 0;

    private bool skipOnboarding;

    /// <summary>The longest test-only delay, in milliseconds.</summary>
    public const int MaxTestDelayMs = 120_000;

    /// <summary><c>--test-startup-delay &lt;ms&gt;</c> (test only): startup waits this long first (a hung startup).</summary>
    public int TestStartupDelayMs { get; private set; }

    /// <summary><c>--test-shutdown-delay &lt;ms&gt;</c> (test only): shutdown waits this long after hiding the window (a slow shutdown).</summary>
    public int TestShutdownDelayMs { get; private set; }

    /// <summary>
    /// <c>--test-crash &lt;ui|threadpool|task&gt;</c> (test only, needs <c>--config-root</c>): once started, throws on the UI
    /// thread, on a thread-pool thread, or in a task nobody observes, to test the crash logging (5a P13).
    /// </summary>
    public string? TestCrash { get; private set; }

    /// <summary>The smallest and largest <c>--text-scale</c>.</summary>
    public const double MinTextScale = 1.0;

    public const double MaxTextScale = 2.25;

    /// <summary>
    /// <c>--ui-language &lt;tag&gt;</c> (test only): the culture of the help pack (<c>en-US</c>, <c>qps-ploc</c> or any embedded pack),
    /// instead of the Windows display language. Numbers are not affected (see <see cref="Culture"/>). Null when not given.
    /// </summary>
    public string? UiLanguage { get; private set; }

    /// <summary><c>--text-scale &lt;1.0-2.25&gt;</c> (test only): stands in for Windows "Text size". Null when not given.</summary>
    public double? TextScale { get; private set; }

    /// <summary><c>--high-contrast-test</c> (test only): the high-contrast renderer mapping applies as if Windows high contrast were on.</summary>
    public bool HighContrastTest { get; private set; }

    /// <summary><c>--culture &lt;tag&gt;</c> (test only): the culture numbers are shown in, instead of the Windows region. Null when not given.</summary>
    public string? Culture { get; private set; }

    /// <summary><c>--self-test-steps &lt;a,b,...&gt;</c>: run only these self-test steps (plus <c>startup</c> and <c>waterfall-attached</c>). Null = all.</summary>
    public IReadOnlyList<string>? SelfTestSteps { get; private set; }

    /// <summary>What was wrong with the command line, in plain language. Empty when it was fine.</summary>
    public IReadOnlyList<string> Errors => errors;

    public static CommandLine Parse(string[] args)
    {
        ArgumentNullException.ThrowIfNull(args);
        var cl = new CommandLine();
        for (int i = 0; i < args.Length; i++)
        {
            string arg = args[i] ?? "";
            string name = arg;
            string? inline = null;
            int eq = arg.IndexOf('=', StringComparison.Ordinal);
            if (arg.StartsWith("--", StringComparison.Ordinal) && eq > 2)
            {
                name = arg[..eq];
                inline = arg[(eq + 1)..];
            }

            switch (name)
            {
                case "--config-root":
                    cl.ConfigRoot = cl.Value(args, ref i, name, inline) ?? cl.ConfigRoot;
                    break;
                case "--adapter":
                    if (cl.Value(args, ref i, name, inline) is { } adapter)
                    {
                        cl.SetAdapter(adapter);
                    }

                    break;
                case "--source":
                    cl.Source = cl.Value(args, ref i, name, inline) ?? cl.Source;
                    break;
                case "--iq-file":
                    cl.IqFile = cl.Value(args, ref i, name, inline) ?? cl.IqFile;
                    break;
                case "--self-test":
                    if (cl.Value(args, ref i, name, inline) is { } seconds)
                    {
                        cl.SetSelfTestSeconds(seconds);
                    }

                    break;
                case "--self-test-out":
                    cl.SelfTestOut = cl.Value(args, ref i, name, inline) ?? cl.SelfTestOut;
                    break;
                case "--self-test-import":
                    cl.SelfTestImport = cl.Value(args, ref i, name, inline) ?? cl.SelfTestImport;
                    break;
                case "--screenshot":
                    cl.Screenshot = cl.Value(args, ref i, name, inline) ?? cl.Screenshot;
                    break;
                case "--simulate-engine-failure":
                    cl.Flag(name, inline, () => cl.SimulateEngineFailure = true);
                    break;
                case "--mute":
                    cl.Flag(name, inline, () => cl.Mute = true);
                    break;
                case "--skip-onboarding":
                    cl.Flag(name, inline, () => cl.skipOnboarding = true);
                    break;
                case "--test-startup-delay":
                    if (cl.Value(args, ref i, name, inline) is { } startDelay && cl.DelayMs(name, startDelay) is { } s)
                    {
                        cl.TestStartupDelayMs = s;
                    }

                    break;
                case "--ui-language":
                    if (cl.Value(args, ref i, name, inline) is { } ui)
                    {
                        cl.SetUiLanguage(ui);
                    }

                    break;
                case "--culture":
                    if (cl.Value(args, ref i, name, inline) is { } culture)
                    {
                        cl.SetCulture(culture);
                    }

                    break;
                case "--text-scale":
                    if (cl.Value(args, ref i, name, inline) is { } scale)
                    {
                        cl.SetTextScale(scale);
                    }

                    break;
                case "--high-contrast-test":
                    cl.Flag(name, inline, () => cl.HighContrastTest = true);
                    break;
                case "--self-test-steps":
                    if (cl.Value(args, ref i, name, inline) is { } steps)
                    {
                        cl.SetSteps(steps);
                    }

                    break;
                case "--test-crash":
                    if (cl.Value(args, ref i, name, inline) is { } crash)
                    {
                        if (crash is "ui" or "threadpool" or "task")
                        {
                            cl.TestCrash = crash;
                        }
                        else
                        {
                            cl.errors.Add($"--test-crash must be ui, threadpool or task, not \"{crash}\".");
                        }
                    }

                    break;
                case "--test-shutdown-delay":
                    if (cl.Value(args, ref i, name, inline) is { } stopDelay && cl.DelayMs(name, stopDelay) is { } d)
                    {
                        cl.TestShutdownDelayMs = d;
                    }

                    break;
                default:
                    cl.errors.Add(arg.StartsWith('-')
                        ? $"Unknown option: {arg}"
                        : $"Unexpected argument: {arg}");
                    break;
            }
        }

        if (cl.TestCrash is not null && string.IsNullOrWhiteSpace(cl.ConfigRoot))
        {
            cl.errors.Add("--test-crash needs --config-root (it must never touch your own settings).");
        }

        return cl;
    }

    /// <summary>
    /// The single-instance key for a config root (P17): <c>"ZeeSDR-"</c> + a hash of the full path, ignoring case and a
    /// trailing separator, so two launches with the same root find each other and different roots never collide.
    /// </summary>
    public static string InstanceKey(string configRoot)
    {
        ArgumentNullException.ThrowIfNull(configRoot);
        string normal = configRoot.Trim().TrimEnd('\\', '/').Replace('/', '\\').ToUpperInvariant();
        byte[] hash = SHA256.HashData(Encoding.UTF8.GetBytes(normal));
        return "ZeeSDR-" + Convert.ToHexString(hash, 0, 16);
    }

    private string? Value(string[] args, ref int i, string name, string? inline)
    {
        if (inline is not null)
        {
            if (inline.Length == 0)
            {
                errors.Add($"{name} needs a value.");
                return null;
            }

            return inline;
        }

        if (i + 1 >= args.Length || args[i + 1] is null || args[i + 1].StartsWith("--", StringComparison.Ordinal))
        {
            errors.Add($"{name} needs a value.");
            return null;
        }

        i++;
        return args[i];
    }

    private void Flag(string name, string? inline, Action set)
    {
        if (inline is not null)
        {
            errors.Add($"{name} takes no value.");
            return;
        }

        set();
    }

    private void SetAdapter(string value)
    {
        string v = value.Trim();
        if (v.Equals("default", StringComparison.OrdinalIgnoreCase) || v.Equals("warp", StringComparison.OrdinalIgnoreCase))
        {
            Adapter = v.Equals("warp", StringComparison.OrdinalIgnoreCase) ? "warp" : "default";
            return;
        }

        if (int.TryParse(v, NumberStyles.None, CultureInfo.InvariantCulture, out int index) && index >= 0)
        {
            Adapter = index.ToString(CultureInfo.InvariantCulture);
            return;
        }

        errors.Add($"--adapter must be default, warp or an adapter number, not \"{value}\".");
    }

    private static bool IsTag(string v) => TagPattern.IsMatch(v);

    private static readonly System.Text.RegularExpressions.Regex TagPattern =
        new(@"^[A-Za-z]{2,3}(-[A-Za-z0-9]{2,8})*$", System.Text.RegularExpressions.RegexOptions.CultureInvariant);

    private void SetUiLanguage(string value)
    {
        string v = value.Trim();
        if (IsTag(v))
        {
            UiLanguage = v;
            return;
        }

        errors.Add($"--ui-language must be a language tag such as en-US or qps-ploc, not \"{value}\".");
    }

    private void SetCulture(string value)
    {
        string v = value.Trim();
        if (IsTag(v))
        {
            try
            {
                Culture = CultureInfo.GetCultureInfo(v, predefinedOnly: true).Name;
                return;
            }
            catch (CultureNotFoundException)
            {
                // fall through to the error
            }
        }

        errors.Add($"--culture must be a Windows culture tag such as en-US or de-DE, not \"{value}\".");
    }

    private void SetTextScale(string value)
    {
        if (double.TryParse(value.Trim(), NumberStyles.Float, CultureInfo.InvariantCulture, out double s)
            && double.IsFinite(s) && s >= MinTextScale && s <= MaxTextScale)
        {
            TextScale = s;
            return;
        }

        errors.Add($"--text-scale must be a number from 1.0 to 2.25, not \"{value}\".");
    }

    private void SetSteps(string value)
    {
        string[] parts = value.Split(',', StringSplitOptions.TrimEntries);
        if (parts.Length > 0 && parts.All(p => p.Length > 0 && p.All(c => char.IsAsciiLetterOrDigit(c) || c == '-')))
        {
            SelfTestSteps = parts;
            return;
        }

        errors.Add($"--self-test-steps must be step names separated by commas, not \"{value}\".");
    }

    private int? DelayMs(string name, string value)
    {
        if (int.TryParse(value.Trim(), NumberStyles.None, CultureInfo.InvariantCulture, out int ms) && ms <= MaxTestDelayMs)
        {
            return ms;
        }

        errors.Add($"{name} must be a whole number of milliseconds from 0 to {MaxTestDelayMs}, not \"{value}\".");
        return null;
    }

    private void SetSelfTestSeconds(string value)
    {
        if (int.TryParse(value.Trim(), NumberStyles.None, CultureInfo.InvariantCulture, out int s) && s <= MaxSelfTestSeconds)
        {
            SelfTestSeconds = s;
            return;
        }

        errors.Add($"--self-test must be a whole number of seconds from 0 to {MaxSelfTestSeconds}, not \"{value}\".");
    }
}
