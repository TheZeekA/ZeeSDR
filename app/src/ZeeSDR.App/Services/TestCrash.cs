// SPDX-License-Identifier: GPL-3.0-or-later
using System.Runtime.InteropServices;
using Microsoft.UI.Dispatching;
using ZeeSDR.Shell.Storage;

namespace ZeeSDR.App.Services;

/// <summary>
/// <c>--test-crash &lt;ui|threadpool|task&gt;</c> (test only, with <c>--config-root</c>): a deliberate failure to test the
/// crash logging (5a P13). The Windows crash dialog and Windows Error Reporting's UI are switched off first (ruling I7),
/// so a test run never leaves a dialog on the desktop.
/// </summary>
internal static class TestCrash
{
    private const uint SemNoGpFaultErrorBox = 0x0002;
    private const uint WerFaultReportingNoUi = 0x0020;

    public static void Run(string kind, FileLog log)
    {
        ArgumentNullException.ThrowIfNull(log);
        try
        {
            _ = SetErrorMode(SemNoGpFaultErrorBox);
            _ = WerSetFlags(WerFaultReportingNoUi);
        }
        catch (Exception e) when (e is EntryPointNotFoundException or DllNotFoundException)
        {
            log.Warn("test crash: couldn't switch the crash dialog off: " + e.Message);
        }
        log.Info("test crash: " + kind);
        string message = "ZeeSDR test crash (" + kind + ")";
        switch (kind)
        {
            case "ui":
                DispatcherQueue.GetForCurrentThread().TryEnqueue(() => throw new InvalidOperationException(message));
                break;
            case "threadpool":
                ThreadPool.QueueUserWorkItem(_ => throw new InvalidOperationException(message));
                break;
            case "task":
                Unobserved(message);
                _ = Task.Run(async () =>
                {
                    await Task.Delay(200).ConfigureAwait(false);
                    GC.Collect();
                    GC.WaitForPendingFinalizers();
                    GC.Collect();
                });
                break;
        }
    }

    /// <summary>A faulted task nobody looks at (in its own frame, so nothing keeps it alive).</summary>
    [System.Runtime.CompilerServices.MethodImpl(System.Runtime.CompilerServices.MethodImplOptions.NoInlining)]
    private static void Unobserved(string message) => _ = Task.Run(() => throw new InvalidOperationException(message));

    [DllImport("kernel32.dll")]
    private static extern uint SetErrorMode(uint mode);

    [DllImport("kernel32.dll")] // WerSetFlags lives in kernel32, not wer.dll
    private static extern int WerSetFlags(uint flags);
}
