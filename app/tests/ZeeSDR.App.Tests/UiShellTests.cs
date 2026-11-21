// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text.RegularExpressions;
using FlaUI.Core.AutomationElements;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.App.Tests;

/// <summary>The main window through UI Automation: toolbar, start/stop, single instance and window placement.</summary>
[TestClass]
public sealed partial class UiShellTests
{
    private static readonly TimeSpan FindTimeout = TimeSpan.FromSeconds(30);

    public TestContext TestContext { get; set; } = null!;

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void ToolbarControlsExist()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);

        foreach (string id in new[]
        {
            AutomationIds.StartButton, AutomationIds.SourcePicker, AutomationIds.FrequencyBox, AutomationIds.ModePicker,
            AutomationIds.StatusBar,
        })
        {
            Assert.IsNotNull(s.Find(id, FindTimeout), id);
        }

        // The tier and search are on the toolbar, or (narrower than about 1220 DIP, as here and on CI) in its "More" menu.
        UiToolbar.WaitReady(s);
        s.WaitUntil(() => s.Window.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.ToolbarOverflow)) is not null, FindTimeout,
            $"the compact toolbar (More button) at the test width of {UiSession.TestWidthDip} DIP, as on the CI runner");
        foreach ((string onToolbar, string inMenu) in new[]
        {
            (AutomationIds.TierToggle, AutomationIds.OverflowAdvanced), (AutomationIds.PaletteButton, AutomationIds.OverflowSearch),
        })
        {
            if (s.Window.FindFirstDescendant(cf => cf.ByAutomationId(onToolbar)) is null)
            {
                Assert.IsTrue(UiToolbar.HasMenuItem(s, inMenu), $"{onToolbar} is neither on the toolbar nor {inMenu} in the More menu");
            }
        }

        AutomationElement box = s.Find(AutomationIds.FrequencyBox, FindTimeout);
        string text = "";
        s.WaitUntil(() =>
        {
            text = box.Patterns.Value.Pattern.Value.Value ?? "";
            return ToolbarFrequency().IsMatch(text) && !text.StartsWith("0.", StringComparison.Ordinal);
        }, FindTimeout, "the frequency box to show the tuned frequency");
        StringAssert.Matches(text, ToolbarFrequency());
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void StartButtonStartsAndStops()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        AutomationElement start = s.Find(AutomationIds.StartButton, FindTimeout);

        // Exact labels ("Starting…" contains "Start"), and enabled: the product promises a labelled action works.
        WaitForButton(s, start, "Start", FindTimeout);
        start.Patterns.Invoke.Pattern.Invoke();
        WaitForButton(s, start, "Stop", TimeSpan.FromSeconds(15));
        start.Patterns.Invoke.Pattern.Invoke();
        WaitForButton(s, start, "Start", TimeSpan.FromSeconds(15));
    }

    /// <summary>Waits (bounded) until the button reads exactly <paramref name="label"/> and is enabled; the failure says what it showed.</summary>
    private static void WaitForButton(UiSession s, AutomationElement button, string label, TimeSpan timeout)
    {
        string seen = "";
        try
        {
            s.WaitUntil(() =>
            {
                string name = button.Name;
                bool enabled = button.IsEnabled;
                seen = $"'{name}' enabled={enabled}";
                return name == label && enabled;
            }, timeout, $"the button to read '{label}' and be enabled");
        }
        catch (AssertFailedException e)
        {
            throw new AssertFailedException($"{e.Message} (last seen: {seen})", e);
        }
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void SecondInstanceActivatesFirst()
    {
        UiSession.RequireDesktop();
        CancellationToken ct = TestContext.CancellationToken;
        using UiSession first = UiSession.Start("", ct);
        var psi = new ProcessStartInfo(TestPaths.AppExe)
        {
            UseShellExecute = false,
            Environment = { [TestPaths.NoAudioVariable] = "1", [TestPaths.NoRtlSdrVariable] = "1" },
            WorkingDirectory = Path.GetDirectoryName(TestPaths.AppExe)!,
            Arguments = $"--config-root \"{first.ConfigRoot}\" --adapter warp --mute",
        };

        Process? second = null;
        try
        {
            second = Process.Start(psi);
            Assert.IsNotNull(second);
            Process proc = second;
            Bounded.Wait(() => proc.HasExited, TimeSpan.FromSeconds(15), "the second instance to hand over and exit", ct);
            Assert.AreEqual(0, proc.ExitCode, "the second instance exits cleanly");
            Assert.IsFalse(first.Process.HasExited, "the first instance keeps running");
            Assert.IsNotNull(first.Find(AutomationIds.MainWindow, FindTimeout));
            Assert.AreEqual(0, first.Close(), "the first instance exits cleanly (R32)");
        }
        finally
        {
            if (second is not null)
            {
                UiSession.Kill(second);
                second.Dispose();
            }
        }
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void RelaunchDuringShutdownStartsANewInstance()
    {
        UiSession.RequireDesktop();
        CancellationToken ct = TestContext.CancellationToken;

        // The first instance takes 8 s to shut down (test-only delay after its window is hidden).
        using UiSession first = UiSession.Start("--test-shutdown-delay 8000", ct);
        nint firstWindow = first.Process.MainWindowHandle;
        first.Process.CloseMainWindow();
        Bounded.Wait(() => !IsWindowVisible(firstWindow), TimeSpan.FromSeconds(15), "the first window to hide as it shuts down", ct);
        Assert.IsFalse(first.Process.HasExited, "the first instance is still shutting down");

        var psi = new ProcessStartInfo(TestPaths.AppExe)
        {
            UseShellExecute = false,
            Environment = { [TestPaths.NoAudioVariable] = "1", [TestPaths.NoRtlSdrVariable] = "1" },
            WorkingDirectory = Path.GetDirectoryName(TestPaths.AppExe)!,
            Arguments = $"--config-root \"{first.ConfigRoot}\" --adapter warp --mute",
        };

        Process? second = null;
        try
        {
            second = Process.Start(psi);
            Assert.IsNotNull(second);
            Process proc = second;
            Bounded.Wait(() => first.Process.HasExited, TimeSpan.FromSeconds(45), "the first instance to finish shutting down", ct);
            Assert.AreEqual(0, first.Process.ExitCode, "the first instance exits cleanly (R32)");
            Assert.IsFalse(firstWindow != 0 && IsWindowVisible(firstWindow), "the dying window was not shown again");
            Bounded.Wait(() =>
            {
                Assert.IsFalse(proc.HasExited, $"the relaunch exited (code {(proc.HasExited ? proc.ExitCode : 0)}) instead of starting");
                proc.Refresh();
                return proc.MainWindowHandle != 0 && IsWindowVisible(proc.MainWindowHandle);
            }, TimeSpan.FromSeconds(60), "the relaunched instance's window", ct);

            // The relaunch has no --skip-onboarding, so its fresh root shows the first-run wizard: it must close cleanly
            // with the wizard open (R32).
            proc.CloseMainWindow();
            Bounded.Wait(() => proc.HasExited, TimeSpan.FromSeconds(30), "the relaunched instance to close", ct);
            Assert.AreEqual(0, proc.ExitCode, "the relaunched instance exits cleanly with the wizard open (R32)");
        }
        finally
        {
            if (second is not null)
            {
                if (!second.HasExited)
                {
                    second.CloseMainWindow();
                    try
                    {
                        Process p = second;
                        Bounded.Wait(() => p.HasExited, TimeSpan.FromSeconds(30), "the relaunched instance to close", ct);
                    }
                    catch (AssertFailedException)
                    {
                        // Killed below.
                    }
                }

                UiSession.Kill(second);
                second.Dispose();
            }
        }
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void WindowPlacementRestored()
    {
        UiSession.RequireDesktop();
        CancellationToken ct = TestContext.CancellationToken;

        // Physical pixels on this thread, as ZeeSDR (per-monitor aware) sees them; the test host is DPI-unaware otherwise.
        nint previous = SetThreadDpiAwarenessContext(PerMonitorAwareV2);
        try
        {
            ResizeCloseAndRestore(ct);
        }
        finally
        {
            SetThreadDpiAwarenessContext(previous);
        }
    }

    private static void ResizeCloseAndRestore(CancellationToken ct)
    {
        string root;
        int width;
        int height;
        using (UiSession s = UiSession.Start("", ct))
        {
            root = s.ConfigRoot;
            nint hwnd = s.Process.MainWindowHandle;

            // 1000 x 700 DIP, in this monitor's pixels: at 150 % a 1000 px window would be below the 800 DIP minimum.
            double scale = GetDpiForWindow(hwnd) / 96.0;
            width = (int)Math.Round(1000 * scale);
            height = (int)Math.Round(700 * scale);
            Assert.IsTrue(GetWindowRect(hwnd, out Rect before), "GetWindowRect");
            Assert.IsTrue(SetWindowPos(hwnd, 0, before.Left, before.Top, width, height, SwpNoZOrder | SwpNoActivate), "SetWindowPos");
            s.WaitUntil(() => GetWindowRect(hwnd, out Rect r) && r.Width == width && r.Height == height, TimeSpan.FromSeconds(10), "the resize");
            Assert.AreEqual(0, s.Close(), "exit code after closing");
        }

        using (UiSession again = UiSession.Start("", ct, root))
        {
            nint hwnd = again.Process.MainWindowHandle;
            Rect r = default;
            again.WaitUntil(() => GetWindowRect(hwnd, out r) && Math.Abs(r.Width - width) <= 2 && Math.Abs(r.Height - height) <= 2,
                TimeSpan.FromSeconds(10), "the restored size");
            Assert.AreEqual(width, r.Width, 2.0);
            Assert.AreEqual(height, r.Height, 2.0);
        }
    }

    /// <summary>
    /// The window drags by the toolbar's gaps (P12): a drag that starts on the pixel just right of the mode picker (in its
    /// 8 DIP margin, not on a control) moves the window.
    /// </summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void WindowDragsByToolbarGap()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);

        System.Drawing.Rectangle mode = s.Find(AutomationIds.ModePicker, FindTimeout).BoundingRectangle;
        System.Drawing.Rectangle before = s.Window.BoundingRectangle;
        double scale = ScaleOf(s);
        var from = new System.Drawing.Point(mode.Right + (int)Math.Max(1, Math.Round(2 * scale)), mode.Top + (mode.Height / 2));
        var to = new System.Drawing.Point(from.X + (int)Math.Round(60 * scale), from.Y + (int)Math.Round(40 * scale));
        s.Window.Focus();
        FlaUI.Core.Input.Mouse.Drag(from, to);

        System.Drawing.Rectangle now = before;
        s.WaitUntil(() => (now = s.Window.BoundingRectangle).Location != before.Location, Bounded.Io,
            $"the window to move after a drag from ({from.X},{from.Y}) beside the mode picker {mode} (window {before})");
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    /// <summary>The caption buttons' width the title bar leaves free (its <c>CaptionColumn</c>'s default).</summary>
    internal const double CaptionButtonsDip = 138;

    /// <summary>
    /// UIA pixels per DIP for the session's window, from the Start button's fixed 36 DIP height: in the same coordinates as
    /// <c>BoundingRectangle</c> and the mouse, whatever this test process's DPI awareness.
    /// </summary>
    internal static double ScaleOf(UiSession s)
    {
        double h = s.Find(AutomationIds.StartButton, FindTimeout).BoundingRectangle.Height;
        return h > 0 ? h / 36.0 : 1;
    }

    [GeneratedRegex(@"^\d+\.\d{3} \d{3} MHz$")]
    private static partial Regex ToolbarFrequency();

    private const uint SwpNoZOrder = 0x0004;
    private const uint SwpNoActivate = 0x0010;

    [StructLayout(LayoutKind.Sequential)]
    private struct Rect
    {
        public int Left;
        public int Top;
        public int Right;
        public int Bottom;

        public readonly int Width => Right - Left;

        public readonly int Height => Bottom - Top;
    }

    [DllImport("user32.dll", SetLastError = true)]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool GetWindowRect(nint hwnd, out Rect rect);

    private static readonly nint PerMonitorAwareV2 = -4;

    [DllImport("user32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool IsWindowVisible(nint hwnd);

    [DllImport("user32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    private static extern uint GetDpiForWindow(nint hwnd);

    [DllImport("user32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    private static extern nint SetThreadDpiAwarenessContext(nint context);

    [DllImport("user32.dll", SetLastError = true)]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool SetWindowPos(nint hwnd, nint after, int x, int y, int cx, int cy, uint flags);
}
