// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Devices;

namespace ZeeSDR.Shell.Tests.Fakes;

/// <summary>
/// A driver installer for tests: never launches anything. <see cref="InstallAsync"/> counts the call and returns
/// <see cref="Result"/>, or waits for <see cref="Gate"/> when it is set (an install still running).
/// </summary>
internal sealed class FakeDriverInstaller : IDriverInstaller
{
    public bool IsAvailable { get; set; } = true;

    public bool IsHelperRunning { get; set; }

    public int Launches { get; private set; }

    public List<string> InstanceIds { get; } = [];

    public DriverInstallResult Result { get; set; } = new(DriverInstallOutcome.Installed, 0, "installed");

    /// <summary>When set, the install waits for it (then returns <see cref="Result"/>).</summary>
    public TaskCompletionSource? Gate { get; set; }

    /// <summary>Runs when an install starts (for example: plug the dongle into WinUSB in the fake probe).</summary>
    public Action? OnInstall { get; set; }

    public async Task<DriverInstallResult> InstallAsync(string instanceId, nint ownerHwnd, CancellationToken ct)
    {
        Launches++;
        InstanceIds.Add(instanceId);
        OnInstall?.Invoke();
        if (Gate is { } gate)
        {
            await gate.Task.ConfigureAwait(false);
        }

        return Result;
    }
}
