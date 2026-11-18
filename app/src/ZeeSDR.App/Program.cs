// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using System.Runtime.InteropServices;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml;
using Microsoft.Windows.AppLifecycle;
using ZeeSDR.Shell.Storage;

namespace ZeeSDR.App;

/// <summary>
/// The entry point (<c>DISABLE_XAML_GENERATED_MAIN</c>). One ZeeSDR runs per config root (P17): a second launch with the
/// same root hands its activation to the first, which comes to the front, and exits with code 0.
/// </summary>
public static class Program
{
    private static readonly TimeSpan RedirectTimeout = TimeSpan.FromSeconds(10);
    private static int exitCode;

    /// <summary>The process exit code, returned when the window closes (the self-test sets it).</summary>
    public static int ExitCode
    {
        get => Volatile.Read(ref exitCode);
        set => Volatile.Write(ref exitCode, value);
    }

    [STAThread]
    public static int Main(string[] args)
    {
        WinRT.ComWrappersSupport.InitializeComWrappers();
        CommandLine cl = CommandLine.Parse(args ?? []);
        if (!IsFirstInstance(cl))
        {
            return 0;
        }

        Application.Start(p =>
        {
            var context = new DispatcherQueueSynchronizationContext(DispatcherQueue.GetForCurrentThread());
            SynchronizationContext.SetSynchronizationContext(context);
            _ = new App(cl);
        });
        return ExitCode;
    }

    /// <summary>The config root the instance key is made from: the <c>--config-root</c> folder, or <c>%APPDATA%\ZeeSDR</c>.</summary>
    private static string KeyRoot(CommandLine cl)
    {
        if (string.IsNullOrWhiteSpace(cl.ConfigRoot))
        {
            return AppPaths.Default().Root;
        }

        try
        {
            return Path.GetFullPath(cl.ConfigRoot);
        }
        catch (Exception e) when (e is ArgumentException or NotSupportedException or PathTooLongException)
        {
            return cl.ConfigRoot; // the startup error page reports it
        }
    }

    /// <summary>
    /// Registers this process for its config root's key, or redirects the activation to the process that already has
    /// it. The WinRT calls run on a thread-pool (MTA) thread, so this STA thread never has to pump for them; every wait
    /// is bounded, and when anything goes wrong this process simply runs.
    /// </summary>
    private static bool IsFirstInstance(CommandLine cl)
    {
        string key = CommandLine.InstanceKey(KeyRoot(cl));
        Task<bool> decide = Task.Run(() =>
        {
            AppInstance instance = AppInstance.FindOrRegisterForKey(key);
            if (instance.IsCurrent)
            {
                instance.Activated += OnActivated;
                return true;
            }

            AppActivationArguments activation = AppInstance.GetCurrent().GetActivatedEventArgs();
            AllowSetForegroundWindow(instance.ProcessId); // so the first instance may come to the front
            instance.RedirectActivationToAsync(activation).AsTask().Wait(RedirectTimeout);
            return false;
        });

        try
        {
            return !decide.Wait(RedirectTimeout + TimeSpan.FromSeconds(5)) || decide.Result;
        }
        catch (AggregateException e)
        {
            Trace.WriteLine("ZeeSDR: single-instance check failed: " + e.InnerException?.Message);
            return true;
        }
    }

    /// <summary>Set by the app once its window exists: brings the window to the front. Called on any thread.</summary>
    public static Action? SecondLaunch { get; set; }

    /// <summary>A second launch redirected here (a thread-pool thread).</summary>
    private static void OnActivated(object? sender, AppActivationArguments args)
    {
        try
        {
            SecondLaunch?.Invoke();
        }
#pragma warning disable CA1031 // Never throw into the activation callback.
        catch (Exception e)
#pragma warning restore CA1031
        {
            Trace.WriteLine("ZeeSDR: bringing the window to the front failed: " + e.Message);
        }
    }

    [DllImport("user32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool AllowSetForegroundWindow(uint processId);
}
