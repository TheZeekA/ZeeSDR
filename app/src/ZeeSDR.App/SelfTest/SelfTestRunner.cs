// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text;
using ZeeSDR.App.Composition;
using ZeeSDR.App.Views;
using ZeeSDR.Native.Interop;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Settings;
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
            await Step("sources", TimeSpan.FromSeconds(5), SourcesAsync).ConfigureAwait(true);
            await Step("start", TimeSpan.FromSeconds(10), StartAsync).ConfigureAwait(true);
            await Step("tune", TimeSpan.FromSeconds(5), TuneAsync).ConfigureAwait(true);
            await Step("tier", TimeSpan.FromSeconds(10), TierAsync).ConfigureAwait(true);
        }
        else
        {
            Write($"INFO startup failed: {r.Title}: {OneLine(r.Message)}");
            await Step("startup-error-page", TimeSpan.FromSeconds(10), ErrorPageAsync).ConfigureAwait(true);
        }

        await Step("shutdown", ShutdownStepTimeout, ShutdownAsync).ConfigureAwait(true);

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

    private async Task<string?> ErrorPageAsync() =>
        await WaitFor(() => c.Window.Content is StartupErrorPage, TimeSpan.FromSeconds(8)).ConfigureAwait(true)
            ? null
            : $"the window shows {c.Window.Content?.GetType().Name ?? "nothing"}";

    private async Task<string?> ShutdownAsync()
    {
        EngineResult r = await c.ShutdownAsync().ConfigureAwait(true);
        return r.Ok ? null : $"{r.Status} {r.Message}";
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
