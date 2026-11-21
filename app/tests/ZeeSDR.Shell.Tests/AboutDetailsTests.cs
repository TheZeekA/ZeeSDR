// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;

namespace ZeeSDR.Shell.Tests;

/// <summary>The About box's "Copy details" (5a P14): invariant text for a bug report, never a path with the user name.</summary>
[TestClass]
public class AboutDetailsTests
{
    [TestMethod]
    public void InvariantAndNoUserName()
    {
        string text = AboutDetails.Text(new AppVersion("0.5.0", "1a2b3c4d5e6f"), "3", "3", new Version(10, 0, 26300, 0), "X64",
            CultureInfo.GetCultureInfo("de-DE"), CultureInfo.GetCultureInfo("de-DE"), selfTest: false, customConfigRoot: false);
        StringAssert.Contains(text, "ZeeSDR 0.5.0 (build 1a2b3c4d5e6f)");
        StringAssert.Contains(text, "Engine ABI 3");
        StringAssert.Contains(text, "Renderer ABI 3");
        StringAssert.Contains(text, "Windows 10.0.26300");
        StringAssert.Contains(text, "Architecture X64");
        StringAssert.Contains(text, "UI language de-DE, culture de-DE");
        StringAssert.Contains(text, "Self-test: no");
        StringAssert.Contains(text, @"Log folder: %LOCALAPPDATA%\ZeeSDR\logs");
        Assert.DoesNotContain(Environment.UserName, text.Replace(AboutDetails.ContactEmail, "").Replace(AboutDetails.Author, ""), "never the user name (the author's own contact line aside)");
        StringAssert.Contains(text, "Developed by Teddy Jones, teddyjones@outlook.co.nz");
        StringAssert.Contains(text, "ZeeSDR is built on SDR++ by Alexandre Rouma (AlexandreRouma) and its contributors. https://github.com/AlexandreRouma/SDRPlusPlus");
        StringAssert.Contains(text, "ZeeSDR on GitHub: https://github.com/TheZeekA/ZeeSDR");

        string dev = AboutDetails.Text(new AppVersion("0.5.0", null), "3", "3", new Version(10, 0, 26300, 0), "Arm64",
            CultureInfo.InvariantCulture, CultureInfo.InvariantCulture, selfTest: true, customConfigRoot: true);
        StringAssert.Contains(dev, "ZeeSDR 0.5.0 (development build)");
        StringAssert.Contains(dev, "Self-test: yes");
        StringAssert.Contains(dev, @"Log folder: <--config-root>\logs");
    }
}
