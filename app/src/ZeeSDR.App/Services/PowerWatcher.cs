// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.Windows.System.Power;
using ZeeSDR.Shell.Engine;

namespace ZeeSDR.App.Services;

/// <summary>
/// Whether the PC runs on battery (<see cref="PowerManager.PowerSourceKind"/> is DC). The display clears bloom then
/// (1b P17). <see cref="Changed"/> is raised on the UI thread.
/// </summary>
public sealed class PowerWatcher : IDisposable
{
    private readonly IUiDispatcher ui;
    private readonly Action<string> log;
    private bool subscribed;
    private bool disposed;

    public PowerWatcher(IUiDispatcher ui, Action<string> log)
    {
        this.ui = ui ?? throw new ArgumentNullException(nameof(ui));
        this.log = log ?? throw new ArgumentNullException(nameof(log));
        OnBattery = Read();
        try
        {
            PowerManager.PowerSourceKindChanged += OnKindChanged;
            subscribed = true;
        }
#pragma warning disable CA1031 // No power notifications (for example on a server SKU): stay on what was read.
        catch (Exception e)
#pragma warning restore CA1031
        {
            log("power: no power-source notifications: " + e.Message);
        }
    }

    /// <summary>The power source changed. UI thread.</summary>
    public event Action? Changed;

    /// <summary>True while on battery. UI thread.</summary>
    public bool OnBattery { get; private set; }

    public void Dispose()
    {
        if (disposed)
        {
            return;
        }

        disposed = true;
        if (subscribed)
        {
            try
            {
                PowerManager.PowerSourceKindChanged -= OnKindChanged;
            }
#pragma warning disable CA1031 // Shutting down: nothing to do about it.
            catch (Exception)
#pragma warning restore CA1031
            {
            }
        }
    }

    private bool Read()
    {
        try
        {
            return PowerManager.PowerSourceKind == PowerSourceKind.DC;
        }
#pragma warning disable CA1031 // Unknown power source: assume mains.
        catch (Exception e)
#pragma warning restore CA1031
        {
            log("power: could not read the power source: " + e.Message);
            return false;
        }
    }

    // Raised on a thread-pool thread.
    private void OnKindChanged(object? sender, object e)
    {
        bool battery = Read();
        ui.Post(() =>
        {
            if (disposed || battery == OnBattery)
            {
                return;
            }

            OnBattery = battery;
            Changed?.Invoke();
        });
    }
}
