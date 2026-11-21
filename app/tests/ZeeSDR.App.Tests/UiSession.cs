// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using System.Runtime.InteropServices;
using FlaUI.Core;
using FlaUI.Core.AutomationElements;
using FlaUI.Core.Conditions;
using FlaUI.Core.Definitions;
using FlaUI.UIA3;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.App.Tests;

/// <summary>
/// One running <c>ZeeSDR.exe</c> driven through UI Automation (FlaUI UIA3). It starts with a throwaway config root, the
/// WARP adapter, <c>--mute</c> and a generated I/Q recording. <see cref="Dispose"/> closes the window, waits up to 30 s
/// and kills the process if it is still running, so a test never leaves ZeeSDR behind.
/// </summary>
internal sealed class UiSession : IDisposable
{
    public const string WavName = "zeesdr-ui_100000000Hz.wav";

    private static readonly TimeSpan WindowTimeout = TimeSpan.FromSeconds(60);
    private static readonly TimeSpan CloseTimeout = TimeSpan.FromSeconds(30);
    private static readonly Lazy<string> Wav = new(MakeWav, LazyThreadSafetyMode.ExecutionAndPublication);

    private readonly CancellationToken ct;
    private UIA3Automation? automation;
    private bool disposed;

    private UiSession(Process process, string configRoot, CancellationToken ct)
    {
        Process = process;
        ConfigRoot = configRoot;
        this.ct = ct;
    }

    public Process Process { get; }

    public string ConfigRoot { get; }

    /// <summary>The top-level window of the app.</summary>
    public Window Window { get; private set; } = null!;

    /// <summary>The test recording every session plays (written once per test run).</summary>
    public static string WavPath => Wav.Value;

    /// <summary>
    /// Fails the test as Inconclusive ("no interactive desktop") when there is no input desktop to drive (P18): the only
    /// allowed skip. The self-test still gates.
    /// </summary>
    public static void RequireDesktop()
    {
        nint desk = OpenInputDesktop(0, false, DesktopReadObjects);
        if (desk == 0)
        {
            Assert.Inconclusive("no interactive desktop");
        }

        CloseDesktop(desk);
    }

    /// <summary>
    /// Launches ZeeSDR with <c>--config-root &lt;temp&gt; --adapter warp --mute --iq-file &lt;temp wav&gt;</c> plus
    /// <paramref name="extraArgs"/> and waits up to 60 s for the element <c>ZeeSDR.Main</c>.
    /// <paramref name="configRoot"/> reuses a config root (a restart, which keeps its saved window size); a fresh session
    /// is narrowed to <see cref="TestWidthDip"/> first. <c>--skip-onboarding</c> is added (no first-run wizard, no
    /// TeachingTips) unless <paramref name="onboarding"/> asks for them.
    /// </summary>
    public static UiSession Start(string extraArgs, CancellationToken ct, string? configRoot = null, bool onboarding = false,
        IReadOnlyDictionary<string, string>? environment = null)
    {
        string root = configRoot ?? TestPaths.NewTempDir("ui");
        string skip = onboarding ? "" : " --skip-onboarding";
        var psi = new ProcessStartInfo(TestPaths.AppExe)
        {
            UseShellExecute = false,
            Environment = { [TestPaths.NoAudioVariable] = "1", [TestPaths.NoRtlSdrVariable] = "1" },
            WorkingDirectory = Path.GetDirectoryName(TestPaths.AppExe)!,
            Arguments = $"--config-root \"{root}\" --adapter warp --mute --iq-file \"{WavPath}\"{skip} {extraArgs}",
        };
        foreach (KeyValuePair<string, string> kv in environment ?? new Dictionary<string, string>())
        {
            psi.Environment[kv.Key] = kv.Value;
        }

        Process p = Process.Start(psi) ?? throw new AssertFailedException("Process.Start returned null");
        var session = new UiSession(p, root, ct);
        try
        {
            session.Attach();
            if (configRoot is null)
            {
                session.NarrowToTestWidth(); // a restart keeps the size the first session saved
            }

            return session;
        }
        catch
        {
            session.Dispose();
            throw;
        }
    }

    /// <summary>Waits (bounded) for the element with <paramref name="automationId"/> anywhere in the window.</summary>
    public AutomationElement Find(string automationId, TimeSpan timeout)
    {
        AutomationElement? found = null;
        Bounded.Wait(() =>
        {
            ThrowIfExited();
            found = Window.FindFirstDescendant(cf => cf.ByAutomationId(automationId));
            return found is not null;
        }, timeout, $"the element '{automationId}'", ct);
        return found!;
    }

    /// <summary>
    /// As <see cref="Find"/>, but in the UIA Raw view, for elements hidden from screen readers
    /// (<c>AccessibilityView="Raw"</c>). The element's Name is read when found (cached): find it again for a fresh value.
    /// </summary>
    public AutomationElement FindRaw(string automationId, TimeSpan timeout)
    {
        AutomationElement? found = null;
        Bounded.Wait(() =>
        {
            ThrowIfExited();
            found = TryFindRaw(automationId);
            return found is not null;
        }, timeout, $"the element '{automationId}' (raw view)", ct);
        return found!;
    }

    /// <summary>One Raw-view search (null when absent), with the element's Name cached.</summary>
    public AutomationElement? TryFindRaw(string automationId)
    {
        var request = new CacheRequest
        {
            TreeScope = TreeScope.Element,
            TreeFilter = TrueCondition.Default,
            AutomationElementMode = AutomationElementMode.Full,
        };
        request.Add(automation!.PropertyLibrary.Element.Name);
        request.Add(automation.PropertyLibrary.Element.AutomationId);
        using (request.Activate())
        {
            return Window.FindFirstDescendant(cf => cf.ByAutomationId(automationId));
        }
    }

    /// <summary>
    /// One search for <paramref name="automationId"/> in the window and, in case a popup (a flyout, a menu) is its own
    /// top-level element, in ZeeSDR's other top-level elements. Null when absent.
    /// </summary>
    public AutomationElement? TryFindAnywhere(string automationId)
    {
        if (Window.FindFirstDescendant(cf => cf.ByAutomationId(automationId)) is { } inWindow)
        {
            return inWindow;
        }

        int pid = Process.Id;
        foreach (AutomationElement top in Window.Automation.GetDesktop().FindAllChildren(cf => cf.ByProcessId(pid)))
        {
            if (top.FindFirstDescendant(cf => cf.ByAutomationId(automationId)) is { } found)
            {
                return found;
            }
        }

        return null;
    }

    /// <summary>Waits (bounded) for <see cref="TryFindAnywhere"/> to find <paramref name="automationId"/>.</summary>
    public AutomationElement FindAnywhere(string automationId, TimeSpan timeout)
    {
        AutomationElement? found = null;
        WaitUntil(() => (found = TryFindAnywhere(automationId)) is not null, timeout, $"the element '{automationId}' (window or popup)");
        return found!;
    }

    /// <summary>
    /// Clicks (or double-clicks) the waterfall at the x position of <paramref name="hz"/>, assuming the view shows the whole
    /// recording band: <paramref name="spanHz"/> wide (1.024 MHz for the UI tests' file) around <paramref name="centreHz"/>.
    /// A double-click, since a click snaps to a found signal only on a double-click in practice (B2).
    /// </summary>
    public void ClickWaterfallAtHz(double hz, double centreHz = 100_000_000, double spanHz = 1_024_000, bool doubleClick = true)
    {
        System.Drawing.Rectangle r = Find(AutomationIds.WaterfallView, TimeSpan.FromSeconds(30)).BoundingRectangle;
        double x = r.Left + ((hz - (centreHz - spanHz / 2)) / spanHz * r.Width);
        var at = new System.Drawing.Point((int)Math.Round(x), r.Top + (r.Height / 2));
        Window.Focus();
        FlaUI.Core.Input.Mouse.MoveTo(at);
        if (doubleClick)
        {
            FlaUI.Core.Input.Mouse.DoubleClick(at);
        }
        else
        {
            FlaUI.Core.Input.Mouse.Click(at);
        }
    }

    /// <summary>Waits (bounded) until <paramref name="cond"/> holds, failing early if the app exits.</summary>
    public void WaitUntil(Func<bool> cond, TimeSpan timeout, string what) =>
        Bounded.Wait(() =>
        {
            ThrowIfExited();
            return cond();
        }, timeout, what, ct);

    /// <summary>Closes the window and waits for a clean exit; returns the exit code (or -1 when it had to be killed).</summary>
    public int Close()
    {
        if (!Process.HasExited)
        {
            try
            {
                Process.CloseMainWindow();
            }
            catch (InvalidOperationException)
            {
            }

            try
            {
                Bounded.Wait(() => Process.HasExited, CloseTimeout, "ZeeSDR to exit after closing its window", ct);
            }
            catch (AssertFailedException)
            {
                Kill(Process);
                throw;
            }
        }

        return Process.ExitCode;
    }

    public void Dispose()
    {
        if (disposed)
        {
            return;
        }

        disposed = true;
        try
        {
            if (!Process.HasExited)
            {
                try
                {
                    Process.CloseMainWindow();
                }
                catch (InvalidOperationException)
                {
                }

                WaitQuietly(Process, CloseTimeout, "ZeeSDR to exit after closing its window", ct);
            }
        }
        finally
        {
            Kill(Process, ct);
            automation?.Dispose();
            Process.Dispose();
        }
    }

    /// <summary>Kills <paramref name="p"/> (and its children) if it still runs. Never throws.</summary>
    public static void Kill(Process p, CancellationToken ct = default)
    {
        ArgumentNullException.ThrowIfNull(p);
        try
        {
            if (!p.HasExited)
            {
                p.Kill(entireProcessTree: true);
                WaitQuietly(p, TimeSpan.FromSeconds(10), "ZeeSDR to exit after being killed", ct);
            }
        }
        catch (InvalidOperationException)
        {
            // Already exited.
        }
        catch (System.ComponentModel.Win32Exception)
        {
            // Could not be killed (for example, access denied while it is exiting).
        }
        catch (NotSupportedException)
        {
        }
    }

    /// <summary>A bounded wait for <paramref name="p"/> to exit that never throws (cleanup paths kill afterwards).</summary>
    private static void WaitQuietly(Process p, TimeSpan timeout, string what, CancellationToken ct)
    {
        try
        {
            Bounded.Wait(() => p.HasExited, timeout, what, ct);
        }
        catch (Exception e) when (e is AssertFailedException or OperationCanceledException or InvalidOperationException)
        {
            // Timed out, cancelled or no longer associated: the caller kills (or has killed) it.
        }
    }

    private static string MakeWav()
    {
        string dir = TestPaths.NewTempDir("ui-wav");
        string wav = Path.Combine(dir, WavName);
        IqWavWriter.Write(wav, 1_024_000, 2.0, 200_000, 0.4f, 0.013f, 0x2E5DA7);
        return wav;
    }

    private void Attach()
    {
        automation = new UIA3Automation();
        Bounded.Wait(() =>
        {
            ThrowIfExited();
            Process.Refresh();
            return Process.MainWindowHandle != 0;
        }, WindowTimeout, "the ZeeSDR window", ct);
        Window = automation.FromHandle(Process.MainWindowHandle).AsWindow();
        Find(AutomationIds.MainWindow, WindowTimeout);
    }

    private void ThrowIfExited()
    {
        if (Process.HasExited)
        {
            throw new AssertFailedException($"ZeeSDR exited early with code {Process.ExitCode}");
        }
    }


    /// <summary>
    /// The outer width (DIP) a fresh session's window is narrowed to before a test drives it. GitHub's Windows runners
    /// have a 1024×768 screen, so the window there is about 1009 DIP of client and the toolbar is compact (Simple|Advanced
    /// in the "More" menu); every developer machine runs the UI tests the same way (final re-review N1).
    /// </summary>
    public const double TestWidthDip = 1024;

    /// <summary>Narrows the window to <see cref="TestWidthDip"/> (never widens it), in this monitor's pixels.</summary>
    private void NarrowToTestWidth() => NarrowTo(TestWidthDip);

    /// <summary>Narrows the window to <paramref name="widthDip"/> outer DIP (never widens it), in this monitor's pixels.</summary>
    public void NarrowTo(double widthDip)
    {
        nint hwnd = Process.MainWindowHandle;
        nint previous = SetThreadDpiAwarenessContext(PerMonitorAwareV2); // physical pixels, as ZeeSDR sees them
        try
        {
            int width = (int)Math.Round(widthDip * GetDpiForWindow(hwnd) / 96.0);
            if (!GetWindowRect(hwnd, out Rect r) || r.Right - r.Left <= width)
            {
                return;
            }

            if (!SetWindowPos(hwnd, 0, r.Left, r.Top, width, r.Bottom - r.Top, SwpNoZOrder | SwpNoActivate))
            {
                throw new AssertFailedException($"SetWindowPos failed ({Marshal.GetLastWin32Error()})");
            }

            Bounded.Wait(() => GetWindowRect(hwnd, out Rect now) && Math.Abs(now.Right - now.Left - width) <= 2,
                TimeSpan.FromSeconds(10), "the window to narrow to the test width", ct);
        }
        finally
        {
            SetThreadDpiAwarenessContext(previous);
        }
    }

    private const uint SwpNoZOrder = 0x0004;
    private const uint SwpNoActivate = 0x0010;
    private static readonly nint PerMonitorAwareV2 = -4;

    [StructLayout(LayoutKind.Sequential)]
    private struct Rect
    {
        public int Left;
        public int Top;
        public int Right;
        public int Bottom;
    }

    [DllImport("user32.dll", SetLastError = true)]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool GetWindowRect(nint hwnd, out Rect rect);

    [DllImport("user32.dll", SetLastError = true)]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool SetWindowPos(nint hwnd, nint after, int x, int y, int cx, int cy, uint flags);

    [DllImport("user32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    private static extern uint GetDpiForWindow(nint hwnd);

    [DllImport("user32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    private static extern nint SetThreadDpiAwarenessContext(nint context);
    private const uint DesktopReadObjects = 0x0001;

    // DllImport, not LibraryImport: the generated marshalling would need AllowUnsafeBlocks, which only Native has.
    [DllImport("user32.dll", SetLastError = true)]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    private static extern nint OpenInputDesktop(uint flags, [MarshalAs(UnmanagedType.Bool)] bool inherit, uint desiredAccess);

    [DllImport("user32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool CloseDesktop(nint desktop);
}
