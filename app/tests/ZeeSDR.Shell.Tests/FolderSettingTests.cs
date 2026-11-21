// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using Microsoft.Extensions.Time.Testing;
using ZeeSDR.Shell.Import;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Tests.Fakes;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

/// <summary>The ABI 3 folder setting in the shell (Phase 3a Task 11, folder part).</summary>
[TestClass]
public class FolderSettingTests
{
    public TestContext TestContext { get; set; } = null!;

    /// <summary>The same cases as the engine's folderPathProblem (docs/module-porting.md, "Folder settings").</summary>
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RulesMirrorTheEngine()
    {
        string[] ok =
        [
            "", @"C:\Rec", @"c:\Users\Zoë\ZeeSDR Recordings", @"D:\", @"C:\a\\b\", @"C:\a/b", @"C:\.hidden\x", @"C:\name.with.dots\y",
            @"C:\CONSOLE", @"C:\COM0", @"C:\LPT10", "C:\\con\u0131n$", @"C:\CONINX", @"C:\x" + new string('a', 1010),
        ];
        foreach (string p in ok)
        {
            Assert.IsNull(FolderPath.Problem(p), p);
        }

        (string Path, string Contains)[] bad =
        [
            ("rec", "full path"), (@"\\nas\share\rec", "full path"), (@"\\?\C:\rec", "?"), ("C:rec", "full path"), (@"1:\rec", "full path"),
            (@"é:\rec", "':'"), (@"C:\a\..\b", "\"..\""), (@"C:\a\b.", "space or a dot"), (@"C:\a \b", "space or a dot"), (@"C:\.", "space or a dot"),
            (@"C:\a" + "\0" + "b", "NUL"), (@"C:\a" + "\t" + "b", "control"), (@"C:\a<b", "<"), (@"C:\a?b", "?"), (@"C:\a*b", "*"), (@"C:\a|b", "|"), ("C:\\a\"b", "\""),
            (@"C:\a:b", "':'"), (@"C:\rec\NUL", "NUL"), (@"C:\rec\nul.txt", "nul"), (@"C:\Com1\x", "Com1"), (@"C:\LPT9", "LPT9"), (@"C:\con", "con"), (@"C:\aux.log", "aux"),
            (@"C:\NUL .txt", "NUL"), (@"C:\rec\CONIN$", "CONIN$"), (@"C:\conout$.log", "conout$"), (@"C:\x" + new string('a', 1030), "1024"), ("C:\\a\ud800", "UTF-8"),
        ];
        foreach ((string p, string why) in bad)
        {
            string? problem = FolderPath.Problem(p);
            Assert.IsNotNull(problem, p);
            StringAssert.Contains(problem, why, $"{p}: {problem}");
        }

        Assert.IsNull(FolderPath.Problem(@"C:\" + new string('é', 510)), "1023 bytes: under the limit");
        Assert.IsNotNull(FolderPath.Problem(@"C:\" + new string('é', 511)), "1025 bytes: over it");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void FolderMapsToItsOwnControl()
    {
        SettingDescriptor d = Folder();
        Assert.AreEqual(ControlKind.Folder, ControlKindMapper.Map(d));
        Assert.AreEqual(ControlKind.Readout, ControlKindMapper.Map(d with { ReadOnly = true }));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void TypedFolderIsCheckedBeforeItIsSent()
    {
        var backend = new SettingViewModelTests.DeferredBackend();
        using SettingViewModel vm = Make(backend, out _);
        Assert.AreEqual(ControlKind.Folder, vm.Kind);

        vm.TextValue = @"\\nas\share";
        Assert.IsEmpty(backend.Sent, "a refused path sends nothing");
        StringAssert.Contains(vm.Error, "full path");
        Assert.AreEqual("", vm.TextValue, "the owner's value shows again");

        vm.TextValue = @"D:\Radio\Recordings";
        CollectionAssert.AreEqual((string[])["\"D:\\\\Radio\\\\Recordings\""], backend.Sent.ToArray());

        backend.Release(Shell.Engine.EngineResult.Success);
        vm.TextValue = "";
        Assert.AreEqual("\"\"", backend.Sent[^1], "empty means back to the default folder");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void CopyAsPathQuotesAreTakenOff()
    {
        Assert.AreEqual(@"D:\Radio", FolderPath.Clean("  \"D:\\Radio\"  "), "Explorer's Copy as path");
        Assert.AreEqual("\"D:\\Radio", FolderPath.Clean("\"D:\\Radio"), "an unpaired quote stays (and is refused)");
        Assert.AreEqual("", FolderPath.Clean("\"\""));
        var backend = new SettingViewModelTests.DeferredBackend();
        using SettingViewModel vm = Make(backend, out _);
        vm.TextValue = "\"D:\\Radio\\Recordings\"";
        CollectionAssert.AreEqual((string[])["\"D:\\\\Radio\\\\Recordings\""], backend.Sent.ToArray());
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public async Task BrowseUsesTheFolderPicker()
    {
        var backend = new SettingViewModelTests.DeferredBackend();
        using SettingViewModel vm = Make(backend, out SettingViewModelTests.FakePicker picker);
        picker.NextFolder = @"E:\Recordings";
        await Bounded.RunAsync(async () => { await vm.BrowseCommand.ExecuteAsync(null).ConfigureAwait(false); return 0; },
            Bounded.Io, "browse", TestContext.CancellationToken);
        Assert.IsEmpty(picker.FileRequests, "never the file picker");
        CollectionAssert.AreEqual((string[])["\"E:\\\\Recordings\""], backend.Sent.ToArray());

        backend.Release(Shell.Engine.EngineResult.Success);
        picker.NextFolder = null;
        await Bounded.RunAsync(async () => { await vm.BrowseCommand.ExecuteAsync(null).ConfigureAwait(false); return 0; },
            Bounded.Io, "browse cancelled", TestContext.CancellationToken);
        Assert.HasCount(1, backend.Sent, "a cancelled pick sends nothing");
    }

    /// <summary>Presets and the SDR++ import can never set a folder (ruling I3, P6): their targets are fixed lists.</summary>
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void PresetsAndImportsNeverReachAFolder()
    {
        Assert.IsFalse(SdrppMaps.Targets.Any(t => t.Type is SettingType.Folder or SettingType.File), "no import target is a path");
        Assert.IsFalse(SdrppMaps.Targets.Any(t => t.Id.Owner == "Recorder"));
        string dir = TestPaths.NewTempDir("preset-folder");
        File.WriteAllText(Path.Combine(dir, "evil.json"),
            "{\"schema\":\"zeesdr-preset/1\",\"id\":\"evil\",\"label\":\"Evil\",\"description\":\"d\",\"mode\":\"NFM\",\"folder\":\"C:\\\\x\"}");
        var logs = new List<string>();
        Presets.PresetCatalog c = Presets.PresetCatalog.LoadAsync(TestPaths.NewTempDir("preset-shipped"), dir, logs.Add).GetAwaiter().GetResult();
        Assert.IsNull(c.Get("evil"), "a preset with a folder key is refused: " + string.Join("; ", logs));
    }

    private static SettingDescriptor Folder() =>
        new(new SettingId("Recorder", "folder"), "Recorder", "Folder", "", SettingType.Folder, "folder", 0, 0, 0, [], Json("\"\""), Tier.Advanced, "",
            new SettingHelp("Where recordings are saved.", "d", "e", "w"), [], true, false, []);

    private static SettingViewModel Make(ISettingBackend backend, out SettingViewModelTests.FakePicker picker)
    {
        picker = new SettingViewModelTests.FakePicker();
        return new SettingViewModel(Folder(), Json("\"\""), backend, picker, new QueueDispatcher(), new FakeTimeProvider());
    }

    private static JsonElement Json(string text)
    {
        using var doc = JsonDocument.Parse(text);
        return doc.RootElement.Clone();
    }
}
