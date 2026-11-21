// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Tests;

/// <summary>The app version from <c>InformationalVersion</c> = <c>&lt;semver&gt;+&lt;commit&gt;</c> (5a P14, ruling M5).</summary>
[TestClass]
public class AppVersionTests
{
    [TestMethod]
    [DataRow("0.5.0+1a2b3c4d5e6f", "0.5.0", "1a2b3c4d5e6f")]
    [DataRow("0.5.0", "0.5.0", null)]
    [DataRow("0.5.0-rc.1+abc", "0.5.0-rc.1", null)]
    [DataRow("0.5.0+1A2B3C4", "0.5.0", "1a2b3c4")]
    [DataRow("0.5.0+0123456789abcdef0123456789abcdef01234567", "0.5.0", "0123456789ab")]
    [DataRow("0.5.0+0123456789abcdef0123456789abcdef012345678", "0.5.0", null)]
    [DataRow("0.5.0+12345g7", "0.5.0", null)]
    [DataRow("0.5.0+", "0.5.0", null)]
    public void ParsesCommit(string informational, string semver, string? commit)
    {
        AppVersion v = AppVersion.Parse(informational);
        Assert.AreEqual(semver, v.SemVer);
        Assert.AreEqual(commit, v.Commit);
    }

    [TestMethod]
    public void EmptyIsUnknown()
    {
        Assert.AreEqual("unknown", AppVersion.Parse("").SemVer);
        Assert.AreEqual("unknown", AppVersion.Parse("  ").SemVer);
        Assert.AreEqual("0.5.0+1a2b3c4d5e6f", new AppVersion("0.5.0", "1a2b3c4d5e6f").ToString());
        Assert.AreEqual("0.5.0", new AppVersion("0.5.0", null).ToString());
    }
}
