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
/// <remarks>
/// A launch while the first instance is shutting down must not be lost to a window that is going away. The first instance
/// signals a named "closing" event when its shutdown begins; a new launch that sees it waits (bounded) for that process to
/// exit and then starts on its own. A redirect that still arrives while closing (the two raced) never re-shows the window:
/// it is remembered, and this process starts a new ZeeSDR with its own arguments once it has exited its message loop.
/// </remarks>
public static class Program
{
    private static readonly TimeSpan RedirectTimeout = TimeSpan.FromSeconds(10);
    private static readonly TimeSpan DyingInstanceTimeout = TimeSpan.FromSeconds(60);
    private static readonly object Gate = new();
    private static int exitCode;
    private static EventWaitHandle? closingEvent;
    private static string[] launchArgs = [];
    private static bool closing;
    private static bool exited;
    private static bool relaunchAfterExit;
    private static bool pendingActivation;
    private static Action? secondLaunch;

    /// <summary>The process exit code, returned when the window closes (the self-test sets it).</summary>
    public static int ExitCode
    {
        get => Volatile.Read(ref exitCode);
        set => Volatile.Write(ref exitCode, value);
    }

    /// <summary>
    /// Set by the app once its window exists: brings the window to the front. Called on any thread. A redirect that
    /// arrived before it was set is delivered when it is set.
    /// </summary>
    public static Action? SecondLaunch
    {
        get
        {
            lock (Gate)
            {
                return secondLaunch;
            }
        }

        set
        {
            bool deliver;
            lock (Gate)
            {
                secondLaunch = value;
                deliver = value is not null && pendingActivation && !closing;
                if (deliver)
                {
                    pendingActivation = false;
                }
            }

            if (deliver)
            {
                Invoke(value!);
            }
        }
    }

    [STAThread]
    public static int Main(string[] args)
    {
        WinRT.ComWrappersSupport.InitializeComWrappers();
        launchArgs = args ?? [];
        CommandLine cl = CommandLine.Parse(launchArgs);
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

        // The window is gone: honour a launch that arrived while closing. (The key is released when this process exits;
        // a new instance started here waits for that, because the closing event is set.)
        bool relaunch;
        lock (Gate)
        {
            exited = true;
            relaunch = relaunchAfterExit;
        }

        if (relaunch)
        {
            StartAgain();
        }

        return ExitCode;
    }

    /// <summary>Shutdown has begun (UI thread): later launches start their own instance instead of redirecting here.</summary>
    public static void MarkClosing()
    {
        lock (Gate)
        {
            closing = true;
            pendingActivation = false;
            try
            {
                closingEvent?.Set();
            }
            catch (ObjectDisposedException)
            {
            }
        }
    }

    /// <summary>The name of the "shutting down" event of the instance that holds <paramref name="key"/>.</summary>
    private static string ClosingEventName(string key) => @"Local\" + key + "-closing";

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
    /// The key registration of this process, kept for the life of the process. Owner crash (0.2.0-beta.5, exit
    /// 0xC0000409 in Microsoft.WindowsAppRuntime.dll): the AppInstance owns a Win32 mutex for its key; when it was made on
    /// a thread-pool thread and not kept, its native object was later released on another thread (the finalizer, or the
    /// main thread at exit), ReleaseMutex failed with ERROR_NOT_OWNER and WIL fail-fast the process. It is now made on the
    /// main thread and never collected.
    /// </summary>
    private static AppInstance? registered;

    /// <summary>
    /// Registers this process for its config root's key, or redirects the activation to the process that already has
    /// it. If that process is shutting down, waits for it to exit and tries again. The key is registered on this, the
    /// main STA thread (the thread that owns the key's mutex never changes; see <see cref="registered"/>); only the
    /// blocking waits (the redirect, a dying instance's exit) run on the thread pool, while this thread pumps. Every
    /// wait is bounded, and when anything goes wrong this process simply runs.
    /// </summary>
    private static bool IsFirstInstance(CommandLine cl)
    {
        string key = CommandLine.InstanceKey(KeyRoot(cl));
        try
        {
            for (int attempt = 0; attempt < 3; attempt++)
            {
                AppInstance instance = AppInstance.FindOrRegisterForKey(key);
                if (instance.IsCurrent)
                {
                    registered = instance;
                    closingEvent = new EventWaitHandle(false, EventResetMode.ManualReset, ClosingEventName(key));
                    instance.Activated += OnActivated;
                    return true;
                }

                uint pid = instance.ProcessId;
                if (IsClosing(key))
                {
                    _ = Task.Run(() => WaitForExit(pid)).Wait(DyingInstanceTimeout + RedirectTimeout);
                    continue;
                }

                // The redirect's own arguments come from this thread's current instance (it owns no key, so it holds no
                // mutex); only the wait for the redirect runs on the pool.
                AppActivationArguments activation = AppInstance.GetCurrent().GetActivatedEventArgs();
                AllowSetForegroundWindow(pid); // so the first instance may come to the front
                _ = Task.Run(() => instance.RedirectActivationToAsync(activation).AsTask().Wait(RedirectTimeout)).Wait(RedirectTimeout + RedirectTimeout);
                return false;
            }

            return true; // the old instance never let go of the key: run anyway
        }
#pragma warning disable CA1031 // Any failure of the check: this process simply runs (it was the old behaviour too).
        catch (Exception e)
#pragma warning restore CA1031
        {
            Trace.WriteLine("ZeeSDR: single-instance check failed: " + e.Message);
            return true;
        }
    }

    private static bool IsClosing(string key)
    {
        if (!EventWaitHandle.TryOpenExisting(ClosingEventName(key), out EventWaitHandle? ev))
        {
            return false;
        }

        using (ev)
        {
            return ev.WaitOne(0);
        }
    }

    private static void WaitForExit(uint processId)
    {
        try
        {
            using var p = Process.GetProcessById((int)processId);
            p.WaitForExit(DyingInstanceTimeout);
        }
        catch (Exception e) when (e is ArgumentException or InvalidOperationException or System.ComponentModel.Win32Exception)
        {
            // Already gone.
        }
    }

    /// <summary>A second launch redirected here (a thread-pool thread).</summary>
    private static void OnActivated(object? sender, AppActivationArguments args)
    {
        Action? bring;
        bool startNow = false;
        lock (Gate)
        {
            if (exited)
            {
                startNow = true;
                bring = null;
            }
            else if (closing)
            {
                relaunchAfterExit = true; // never re-show a window that is going away
                bring = null;
            }
            else
            {
                bring = secondLaunch;
                if (bring is null)
                {
                    pendingActivation = true; // the window doesn't exist yet: deliver when it does
                }
            }
        }

        if (startNow)
        {
            StartAgain();
        }
        else if (bring is not null)
        {
            Invoke(bring);
        }
    }

    private static void Invoke(Action action)
    {
        try
        {
            action();
        }
#pragma warning disable CA1031 // Never throw into the activation callback.
        catch (Exception e)
#pragma warning restore CA1031
        {
            Trace.WriteLine("ZeeSDR: bringing the window to the front failed: " + e.Message);
        }
    }

    /// <summary>Starts a new ZeeSDR with this process's arguments (a launch that arrived while this one was closing).</summary>
    private static void StartAgain()
    {
        try
        {
            var psi = new ProcessStartInfo(Environment.ProcessPath ?? Path.Combine(AppContext.BaseDirectory, "ZeeSDR.exe"))
            {
                UseShellExecute = false,
                WorkingDirectory = AppContext.BaseDirectory,
            };
            foreach (string a in launchArgs)
            {
                psi.ArgumentList.Add(a);
            }

            using Process? p = Process.Start(psi);
        }
#pragma warning disable CA1031 // Best effort: the user can start ZeeSDR again.
        catch (Exception e)
#pragma warning restore CA1031
        {
            Trace.WriteLine("ZeeSDR: starting again after a launch during shutdown failed: " + e.Message);
        }
    }

    [DllImport("user32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool AllowSetForegroundWindow(uint processId);
}
