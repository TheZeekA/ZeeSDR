// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Native.Interop;

namespace ZeeSDR.Native.Tests;

[TestClass]
public class AbiVersionTests
{
    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void EngineIs2() => Assert.AreEqual(2u, ZseApi.zse_abi_version());

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void RendererIs1() => Assert.AreEqual(1u, ZsrApi.zsr_abi_version());

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void PublicAccessorsReportTheLoadedVersions()
    {
        Assert.AreEqual(2u, NativeVersions.EngineAbi());
        Assert.AreEqual(1u, NativeVersions.RendererAbi());
    }
}
