// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Native.Interop;

namespace ZeeSDR.Native.Tests;

[TestClass]
public class AbiVersionTests
{
    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void EngineIs3() => Assert.AreEqual(3u, ZseApi.zse_abi_version());

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void RendererIs1() => Assert.AreEqual(1u, ZsrApi.zsr_abi_version());

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void PublicAccessorsReportTheLoadedVersions()
    {
        Assert.AreEqual(3u, NativeVersions.EngineAbi());
        Assert.AreEqual(1u, NativeVersions.RendererAbi());
    }

    /// <summary>The ABI v3 imports bind to the DLL (an EntryPointNotFoundException would fail the test). Whether or not
    /// another test has started the engine in this process, each returns one of the statuses its contract allows.</summary>
    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public unsafe void V3EntryPointsResolve()
    {
        ZseStatus last = ZseApi.zse_last_call_result(null, 0, out nuint needed);
        Assert.IsTrue(last is ZseStatus.NotInitialized or ZseStatus.BufferTooSmall, last.ToString());
        ZseStatus select = ZseApi.zse_select_vfo("no such VFO");
        Assert.IsTrue(select is ZseStatus.NotInitialized or ZseStatus.NotFound, select.ToString());
        ZseStatus call = ZseApi.zse_call("no such owner", "m", null, null, 0, out needed);
        Assert.IsTrue(call is ZseStatus.NotInitialized or ZseStatus.NotFound, call.ToString());
    }
}
