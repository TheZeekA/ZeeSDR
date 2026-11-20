// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text.Json;
using Microsoft.Extensions.Time.Testing;
using ZeeSDR.Shell.Bookmarks;
using ZeeSDR.Shell.Presets;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Text;
using ZeeSDR.Shell.Tests.Fakes;
using ZeeSDR.Shell.Waterfall;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

/// <summary>Display follows the user's culture; everything saved, sent or exported stays invariant (5a P7).</summary>
[TestClass]
public class CultureSafetyTests
{
    private static readonly string[] Cultures = ["de-DE", "fr-FR", "tr-TR", "ar-SA"];

    /// <summary>Runs <paramref name="body"/> with all culture state set, and restores it.</summary>
    internal static T Under<T>(string tag, Func<T> body)
    {
        CultureInfo oldCulture = CultureInfo.CurrentCulture;
        CultureInfo oldUi = CultureInfo.CurrentUICulture;
        CultureInfo? oldFormat = UiFormat.Explicit;
        try
        {
            var c = CultureInfo.GetCultureInfo(tag);
            CultureInfo.CurrentCulture = c;
            CultureInfo.CurrentUICulture = c;
            UiFormat.Culture = c;
            return body();
        }
        finally
        {
            CultureInfo.CurrentCulture = oldCulture;
            CultureInfo.CurrentUICulture = oldUi;
            UiFormat.Explicit = oldFormat;
        }
    }

    private static (string Shell, string Bookmarks, string Csv) Files() =>
        Capture(new AppPaths(TestPaths.NewTempDir("culture")));

    private static (string Shell, string Bookmarks, string Csv) Capture(AppPaths paths)
    {
        var settings = new AppSettingsStore(paths, new QueueDispatcher(), new FakeTimeProvider(new DateTimeOffset(2026, 11, 17, 8, 0, 0, TimeSpan.Zero)), _ => { });
        settings.Load();
        settings.Update(a => a.TipsSeen.Add("tip1"));
        settings.Flush();

        var store = new BookmarkStore(paths, _ => { });
        store.Add(new Bookmark("FM 1", 100.1e6, 12500.5, "WFM", "note, with comma"));
        store.Flush();
        string bookmarks = File.ReadAllText(paths.BookmarksJson);
        Assert.AreEqual(100.1e6, new BookmarkStore(paths, _ => { }).Shown.Single().FrequencyHz, "read back");
        return (File.ReadAllText(paths.ShellJson), bookmarks, CsvCodec.Write(store.Lists));
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void FilesRoundTripUnderEveryCulture()
    {
        (string shell, string bookmarks, string csv) = Under("en-US", () => (CultureInfo.InvariantCulture, Files())).Item2;
        StringAssert.Contains(bookmarks, "12500.5");
        StringAssert.Contains(csv, "100.100000");

        string presetJson = File.ReadAllText(Path.Combine(TestPaths.RepoRoot, "presets", "fm-broadcast.json"));
        Preset reference = PresetCatalog.Parse(presetJson, shipped: true, out string? problem)!;
        Assert.IsNotNull(reference, problem);

        foreach (string tag in Cultures)
        {
            (string s, string b, string c) = Under(tag, Files);
            Assert.AreEqual(shell, s, $"shell.json under {tag}");
            Assert.AreEqual(bookmarks, b, $"bookmarks.json under {tag}");
            Assert.AreEqual(csv, c, $"CSV under {tag}");
            Preset p = Under(tag, () => PresetCatalog.Parse(presetJson, shipped: true, out _))!;
            Assert.AreEqual(reference.BandwidthHz, p.BandwidthHz, tag);
            Assert.AreEqual(reference.Mode, p.Mode, tag);
            Assert.AreEqual(reference.Label, p.Label, tag);
        }
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void TurkishCasingNeverUsed()
    {
        string[] modes = ["wfm", "nfm", "am", "usb", "lsb", "cw", "iq", "info"];
        Dictionary<string, string?> invariantModes = modes.ToDictionary(m => m, m => RadioModes.Normalize(m));
        Under("tr-TR", () =>
        {
            Assert.IsTrue(FrequencyText.TryParse("100.3MHZ", out double a));
            Assert.AreEqual(100.3e6, a);
            Assert.IsTrue(FrequencyText.TryParse("7.1mhz", out double b));
            Assert.AreEqual(7.1e6, b);
            Assert.IsTrue(FrequencyText.TryParse("12.5KHZ", out double c));
            Assert.AreEqual(12500, c);
            foreach (string mode in modes)
            {
                Assert.AreEqual(invariantModes[mode], RadioModes.Normalize(mode), mode);
                Assert.AreEqual(invariantModes[mode] is not null, RadioModes.All.Contains(mode), mode);
            }

            Assert.AreEqual("radio", SectionIds.Radio);
            return 0;
        });
    }

    private static SettingDescriptor FloatSetting()
    {
        using var doc = JsonDocument.Parse("0");
        return new SettingDescriptor(new SettingId("Radio", "gainTrim"), "Radio", "Trim", "", SettingType.Float, "float", 0, 10, 0.1, [],
            doc.RootElement.Clone(), Tier.Simple, "", SettingHelp.Empty, [], true, false, []);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void EngineValuesInvariant() =>
        Under("de-DE", () =>
        {
            var backend = new SettingViewModelTests.DeferredBackend();
            using var doc = JsonDocument.Parse("0");
            using var vm = new SettingViewModel(FloatSetting(), doc.RootElement.Clone(), backend, new SettingViewModelTests.FakePicker(), new QueueDispatcher(),
                new FakeTimeProvider());
            vm.NumberValue = 0.5;
            Assert.HasCount(1, backend.Sent);
            Assert.AreEqual("0.5", backend.Sent[0], "JSON to the engine uses a dot whatever the culture");
            Assert.AreEqual("0,5 ", ValueText.Format(FloatSetting(), JsonDocument.Parse("0.5").RootElement) + " ", "display uses the comma");
            return 0;
        });
}
