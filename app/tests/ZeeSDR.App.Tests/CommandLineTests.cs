// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.App;

namespace ZeeSDR.App.Tests;

/// <summary>The command-line parser (<c>CommandLine.cs</c> is compiled into this project: it is pure).</summary>
[TestClass]
public sealed class CommandLineTests
{
    [TestMethod]
    [Timeout(30000, CooperativeCancellation = true)]
    public void ParsesKnownFlags()
    {
        CommandLine cl = CommandLine.Parse([
            "--config-root", @"C:\Temp\Zoë root",
            "--adapter", "warp",
            "--source", "RTL-SDR",
            "--iq-file", @"C:\Temp\rec_100000000Hz.wav",
            "--self-test", "90",
            "--self-test-out", @"C:\Temp\out.txt",
            "--simulate-engine-failure",
            "--mute",
        ]);

        Assert.IsEmpty(cl.Errors, string.Join("; ", cl.Errors));
        Assert.AreEqual(@"C:\Temp\Zoë root", cl.ConfigRoot);
        Assert.AreEqual("warp", cl.Adapter);
        Assert.AreEqual("RTL-SDR", cl.Source);
        Assert.AreEqual(@"C:\Temp\rec_100000000Hz.wav", cl.IqFile);
        Assert.AreEqual(90, cl.SelfTestSeconds);
        Assert.AreEqual(@"C:\Temp\out.txt", cl.SelfTestOut);
        Assert.IsTrue(cl.SimulateEngineFailure);
        Assert.IsTrue(cl.Mute);

        CommandLine none = CommandLine.Parse([]);
        Assert.IsEmpty(none.Errors);
        Assert.IsNull(none.ConfigRoot);
        Assert.AreEqual("default", none.Adapter);
        Assert.AreEqual(0, none.SelfTestSeconds);
        Assert.IsFalse(none.Mute);
        Assert.IsFalse(none.SimulateEngineFailure);

        CommandLine delays = CommandLine.Parse(["--test-startup-delay", "60000", "--test-shutdown-delay=5000"]);
        Assert.IsEmpty(delays.Errors, string.Join("; ", delays.Errors));
        Assert.AreEqual(60000, delays.TestStartupDelayMs);
        Assert.AreEqual(5000, delays.TestShutdownDelayMs);
        Assert.AreEqual(0, none.TestStartupDelayMs);
        Assert.AreEqual(0, none.TestShutdownDelayMs);
        Assert.HasCount(1, CommandLine.Parse(["--test-shutdown-delay", "120001"]).Errors);

        Assert.AreEqual("3", CommandLine.Parse(["--adapter", "3"]).Adapter);
        Assert.AreEqual("default", CommandLine.Parse(["--adapter=default"]).Adapter);
        Assert.HasCount(1, CommandLine.Parse(["--adapter", "gpu"]).Errors);
        Assert.HasCount(1, CommandLine.Parse(["--adapter", "-4"]).Errors);
    }

    [TestMethod]
    [Timeout(30000, CooperativeCancellation = true)]
    public void UnknownFlagIsError()
    {
        CommandLine cl = CommandLine.Parse(["--frobnicate", "--mute", "--self-test", "30", "stray"]);

        Assert.HasCount(2, cl.Errors);
        StringAssert.Contains(cl.Errors[0], "--frobnicate");
        StringAssert.Contains(cl.Errors[1], "stray");
        Assert.IsTrue(cl.Mute, "known flags are still read after an unknown one");
        Assert.AreEqual(30, cl.SelfTestSeconds);

        CommandLine missing = CommandLine.Parse(["--config-root"]);
        Assert.HasCount(1, missing.Errors);
        StringAssert.Contains(missing.Errors[0], "--config-root");
    }

    [TestMethod]
    [Timeout(30000, CooperativeCancellation = true)]
    public void SelfTestSecondsOutOfRangeIsError()
    {
        Assert.AreEqual(600, CommandLine.Parse(["--self-test", "600"]).SelfTestSeconds);
        Assert.IsEmpty(CommandLine.Parse(["--self-test", "0"]).Errors);
        foreach (string bad in new[] { "601", "-1", "abc", "1.5", "99999999999" })
        {
            CommandLine cl = CommandLine.Parse(["--self-test", bad]);
            Assert.HasCount(1, cl.Errors, bad);
            Assert.AreEqual(0, cl.SelfTestSeconds, bad);
        }
    }

    [TestMethod]
    [Timeout(30000, CooperativeCancellation = true)]
    public void InstanceKeyIgnoresCaseAndTrailingSeparators()
    {
        string a = CommandLine.InstanceKey(@"C:\Users\Zoë\AppData\Roaming\ZeeSDR");
        Assert.AreEqual(a, CommandLine.InstanceKey(@"c:\users\ZOË\appdata\roaming\zeesdr\"));
        Assert.AreNotEqual(a, CommandLine.InstanceKey(@"C:\Temp\other"));
        StringAssert.StartsWith(a, "ZeeSDR-");
    }

    [TestMethod]
    [Timeout(30000, CooperativeCancellation = true)]
    public void ParsesSelfTestImport()
    {
        CommandLine cl = CommandLine.Parse(["--self-test", "60", "--self-test-import", @"C:\Temp\SDR++ Zoë"]);
        Assert.IsEmpty(cl.Errors, string.Join("; ", cl.Errors));
        Assert.AreEqual(@"C:\Temp\SDR++ Zoë", cl.SelfTestImport);

        Assert.AreEqual(@"D:\sdrpp", CommandLine.Parse([@"--self-test-import=D:\sdrpp"]).SelfTestImport);
        Assert.IsNull(CommandLine.Parse([]).SelfTestImport);
        Assert.HasCount(1, CommandLine.Parse(["--self-test-import"]).Errors, "it needs a folder");
        Assert.HasCount(1, CommandLine.Parse(["--self-test-import", "--mute"]).Errors, "a flag is not a folder");
    }

    [TestMethod]
    [Timeout(30000, CooperativeCancellation = true)]
    public void ParsesScreenshot()
    {
        CommandLine cl = CommandLine.Parse(["--self-test", "60", "--screenshot", @"C:\Temp\Zoë shot.png"]);
        Assert.IsEmpty(cl.Errors, string.Join("; ", cl.Errors));
        Assert.AreEqual(@"C:\Temp\Zoë shot.png", cl.Screenshot);
        Assert.AreEqual(60, cl.SelfTestSeconds);

        Assert.AreEqual(@"D:\main.png", CommandLine.Parse([@"--screenshot=D:\main.png"]).Screenshot);
        Assert.IsNull(CommandLine.Parse([]).Screenshot);
        Assert.HasCount(1, CommandLine.Parse(["--screenshot"]).Errors, "it needs a file");
        Assert.HasCount(1, CommandLine.Parse(["--screenshot", "--mute"]).Errors, "a flag is not a file");
        Assert.HasCount(1, CommandLine.Parse(["--screenshot="]).Errors, "an empty file name");
    }

    /// <summary><c>--skip-onboarding</c> turns the wizard and the tips off; <c>--self-test</c> implies it (plan P1).</summary>
    [TestMethod]
    [Timeout(30000, CooperativeCancellation = true)]
    public void ParsesSkipOnboarding()
    {
        CommandLine cl = CommandLine.Parse(["--skip-onboarding"]);
        Assert.IsEmpty(cl.Errors, string.Join("; ", cl.Errors));
        Assert.IsTrue(cl.SkipOnboarding);

        Assert.IsFalse(CommandLine.Parse([]).SkipOnboarding, "onboarding runs by default");
        Assert.IsTrue(CommandLine.Parse(["--self-test", "60"]).SkipOnboarding, "the self-test implies it");
        Assert.IsFalse(CommandLine.Parse(["--self-test", "0"]).SkipOnboarding, "--self-test 0 is no self-test");
        Assert.HasCount(1, CommandLine.Parse(["--skip-onboarding=yes"]).Errors, "it takes no value");
    }

    /// <summary>The testing switches of 5a P9, with good and bad values.</summary>
    [TestMethod]
    [Timeout(30000, CooperativeCancellation = true)]
    public void TestingSwitchesParsed()
    {
        CommandLine cl = CommandLine.Parse(["--ui-language", "qps-ploc", "--text-scale", "1.5", "--high-contrast-test", "--culture=de-DE", "--self-test-steps", "pseudo-audit, layout-audit"]);
        Assert.IsEmpty(cl.Errors, string.Join("; ", cl.Errors));
        Assert.AreEqual("qps-ploc", cl.UiLanguage);
        Assert.AreEqual(1.5, cl.TextScale);
        Assert.IsTrue(cl.HighContrastTest);
        Assert.AreEqual("de-DE", cl.Culture);
        string[] steps = ["pseudo-audit", "layout-audit"];
        CollectionAssert.AreEqual(steps, cl.SelfTestSteps!.ToArray());

        CommandLine none = CommandLine.Parse([]);
        Assert.IsNull(none.UiLanguage);
        Assert.IsNull(none.TextScale);
        Assert.IsFalse(none.HighContrastTest);
        Assert.IsNull(none.Culture);
        Assert.IsNull(none.SelfTestSteps);

        Assert.AreEqual(1.0, CommandLine.Parse(["--text-scale", "1"]).TextScale);
        Assert.AreEqual(2.25, CommandLine.Parse(["--text-scale", "2.25"]).TextScale);

        CommandLine bad = CommandLine.Parse(["--text-scale", "3"]);
        Assert.HasCount(1, bad.Errors);
        Assert.AreEqual("--text-scale must be a number from 1.0 to 2.25, not \"3\".", bad.Errors[0]);
        Assert.IsNull(bad.TextScale);
        foreach (string v in new[] { "0.9", "abc", "NaN", "Infinity", "2,0", "-1" })
        {
            Assert.HasCount(1, CommandLine.Parse(["--text-scale", v]).Errors, v);
        }

        Assert.HasCount(1, CommandLine.Parse(["--ui-language", "not a tag"]).Errors);
        Assert.HasCount(1, CommandLine.Parse(["--ui-language", "../x"]).Errors);
        Assert.HasCount(1, CommandLine.Parse(["--culture", "xx-nonsense-zz"]).Errors);
        Assert.HasCount(1, CommandLine.Parse(["--culture", "12"]).Errors);
        Assert.HasCount(1, CommandLine.Parse(["--high-contrast-test=1"]).Errors, "it takes no value");
        Assert.HasCount(1, CommandLine.Parse(["--self-test-steps", "a,,b"]).Errors);
        Assert.HasCount(1, CommandLine.Parse(["--self-test-steps", "a b"]).Errors);
        Assert.HasCount(1, CommandLine.Parse(["--text-scale"]).Errors, "needs a value");
    }
}
