// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.RegularExpressions;
using ZeeSDR.Shell.Help;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

/// <summary>
/// Guards for the stable release: the version is defined consistently, and the text about decoders that are not confirmed
/// on real signals says so (Meteor LRPT is experimental and decodes 72 000 symbols a second only).
/// </summary>
[TestClass]
public sealed class ReleaseHonestyTests
{
    private const string Version = "0.2.0";

    private static string Read(params string[] rel) => File.ReadAllText(Path.Combine([TestPaths.RepoRoot, .. rel]));

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void EveryVersionDefinitionIsTheStableRelease()
    {
        Assert.Contains($">{Version}</Version>", Read("app", "src", "ZeeSDR.App", "ZeeSDR.App.csproj"));
        foreach (string cmake in new[] { "CMakeLists.txt", Path.Combine("engine", "CMakeLists.txt"), Path.Combine("render", "CMakeLists.txt") })
        {
            Assert.IsTrue(Regex.IsMatch(Read(cmake), $@"project\(\w+ VERSION {Regex.Escape(Version)} "), cmake);
        }

        Assert.Contains($"[string]$Version = '{Version}'", Read("scripts", "package.ps1"));
        string iss = Read("installer", "zeesdr.iss");
        Assert.Contains($"#define AppVersion \"{Version}\"", iss);
        Assert.Contains($"#define AppFileVersion \"{Version}.0\"", iss);
        Assert.DoesNotContain("-beta", iss);
        Assert.Contains($"version=\"{Version}.0\"", Read("tools", "zeesdr-driver-helper", "zeesdr-driver-helper.manifest"));
        Assert.Contains($"default: '{Version}'", Read(".github", "workflows", "release.yml"));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void MeteorTextSaysExperimentalAndSeventyTwoThousandOnly()
    {
        HelpPack p = HelpPack.Embedded;
        foreach (string key in new[] { "meteor.summary", "meteor.experimental", "meteor.help" })
        {
            string text = p.Text(key);
            Assert.Contains("xperimental", text, key);
            Assert.Contains("72 000", text, key);
        }

        StringAssert.Contains(p.Text("meteor.help"), "80 000");
        Assert.Contains("not yet confirmed", p.Text("sstv.help"));
        Assert.Contains("not yet confirmed", p.Text("aprs.help"));
        Assert.Contains("not yet confirmed", p.Text("satellites.doppler.switchHelp"));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ReleaseNotesNameTheKnownLimits()
    {
        string notes = Read("docs", "release-notes-0.2.0.md");
        foreach (string mustSay in new[] { "experimental", "72 000", "SSTV", "APRS", "Doppler", "celestrak.org", "RTL-SDR", "not code-signed" })
        {
            Assert.Contains(mustSay, notes, StringComparison.OrdinalIgnoreCase);
        }
    }
}