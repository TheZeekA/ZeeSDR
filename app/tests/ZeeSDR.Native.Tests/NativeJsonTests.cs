// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text;
using ZeeSDR.Native.Interop;

namespace ZeeSDR.Native.Tests;

[TestClass]
public unsafe class NativeJsonTests
{
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void GrowsUntilFits()
    {
        int calls = 0;
        int status = NativeJson.Fetch((byte* buf, nuint cap, out nuint needed) =>
        {
            calls++;
            needed = 10000;
            if (cap < 10000)
            {
                return (int)ZseStatus.BufferTooSmall;
            }

            byte[] data = Encoding.UTF8.GetBytes("[1]\0");
            for (int i = 0; i < data.Length; i++) { buf[i] = data[i]; }
            return 0;
        }, out string json);
        Assert.AreEqual(0, status);
        Assert.AreEqual("[1]", json);
        Assert.AreEqual(2, calls);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void GivesUpAfterEightAttempts()
    {
        int calls = 0;
        int status = NativeJson.Fetch((byte* buf, nuint cap, out nuint needed) =>
        {
            calls++;
            needed = cap + 1000;
            return (int)ZseStatus.BufferTooSmall;
        }, out string json);
        Assert.AreEqual(8, status);
        Assert.AreEqual(8, calls);
        Assert.AreEqual("", json);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void StopsOnOtherErrors()
    {
        int calls = 0;
        int status = NativeJson.Fetch((byte* buf, nuint cap, out nuint needed) =>
        {
            calls++;
            needed = 0;
            return (int)ZseStatus.NotFound;
        }, out _);
        Assert.AreEqual((int)ZseStatus.NotFound, status);
        Assert.AreEqual(1, calls);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void RendererLastErrorIsCopied()
    {
        ZsrStatus st = ZsrApi.zsr_set_view(0, 0, 1, 0);
        Assert.AreEqual(ZsrStatus.InvalidArg, st);
        string first = NativeJson.LastZsrError();
        Assert.IsFalse(string.IsNullOrEmpty(first));
        Assert.AreEqual(2u, ZsrApi.zsr_abi_version());
        Assert.AreEqual(first, NativeJson.LastZsrError());
    }
}
