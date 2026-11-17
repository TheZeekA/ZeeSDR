// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.App.Tests;

[TestClass]
public static class AssemblyHooks
{
    [AssemblyCleanup]
    public static void Cleanup() => TestPaths.DeleteTempDirs();
}
