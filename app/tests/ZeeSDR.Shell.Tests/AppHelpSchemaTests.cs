// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Onboarding;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class AppHelpSchemaTests
{
    public TestContext TestContext { get; set; } = null!;

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void LintsClean()
    {
        (IReadOnlyList<SettingDescriptor> s, IReadOnlyDictionary<string, JsonElement> v) = AppHelpSchema.Build(new AppSettings());

        Assert.IsEmpty(SchemaLint.Check(s), string.Join(" | ", SchemaLint.Check(s)));
        CollectionAssert.AreEqual((string[])["coaching", "resetTips"], s.Select(d => d.Id.Key).ToArray());
        Assert.IsTrue(s.All(d => d.Id.Owner == "app.help" && d.Tier == Tier.Advanced && d.Group == "Help" && d.Visible));
        Assert.IsTrue(s.All(d => !string.IsNullOrWhiteSpace(d.Help.Detail) && !string.IsNullOrWhiteSpace(d.Help.Effect) &&
            !string.IsNullOrWhiteSpace(d.Help.WhenToChange)), "full help");
        Assert.AreEqual("Coaching tips in the status bar", s[0].Label);
        Assert.AreEqual(SettingType.Bool, s[0].Type);
        Assert.AreEqual("Show the tips again", s[1].Label);
        Assert.AreEqual(SettingType.Action, s[1].Type);
        Assert.AreEqual(JsonValueKind.True, v["coaching"].ValueKind);
        Assert.IsFalse(v.ContainsKey("resetTips"), "an action has no value");

        (_, IReadOnlyDictionary<string, JsonElement> off) = AppHelpSchema.Build(new AppSettings { Coaching = false });
        Assert.AreEqual(JsonValueKind.False, off["coaching"].ValueKind);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ResetTipsClearsSeenAndMuted()
    {
        using var rig = new MainViewModelTests.MainRig(TestContext);
        Assert.IsTrue(rig.Init().Ok);
        Assert.IsTrue(rig.Catalog.TryGet(new SettingId("app.help", "resetTips"), out _), "the main view-model adds app.help");
        using var tips = new TipScheduler(rig.Main, rig.Catalog, rig.Store, HelpPack.Embedded, rig.Ui, rig.Time);
        var backend = new AppHelpBackend(rig.Store, rig.Catalog, tips, rig.Main.Status, HelpPack.Embedded);
        rig.Store.Update(a =>
        {
            a.TipsSeen.AddRange([TipIds.Tune, TipIds.Gain]);
            a.CoachingMuted.Add(CoachRules.NothingReceived);
        });

        EngineResult r = rig.Complete(backend.InvokeAsync(new SettingId("app.help", "resetTips")));

        Assert.IsTrue(r.Ok, r.Message);
        Assert.IsEmpty(rig.Store.Current.TipsSeen);
        Assert.IsEmpty(rig.Store.Current.CoachingMuted);
        Assert.AreEqual("Tips will show again.", rig.Main.Status.Message);
        Assert.AreEqual(StatusPriority.Info, rig.Main.Status.MessagePriority);
        rig.Time.Advance(AppHelpBackend.ResetMessageTime);
        rig.Ui.RunAll();
        Assert.AreEqual(StatusBarViewModel.DefaultTip, rig.Main.Status.Message, "the message goes after 4 s");

        Assert.AreEqual(EngineStatus.NotFound, rig.Complete(backend.InvokeAsync(new SettingId("app.help", "coaching"))).Status);
        Assert.IsEmpty(rig.CallsOf("SetValueAsync", "SetValueCoalesced", "InvokeActionAsync"), "nothing goes to the engine");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void CoachingSetStoresAndMirrors()
    {
        using var rig = new MainViewModelTests.MainRig(TestContext);
        Assert.IsTrue(rig.Init().Ok);
        using var tips = new TipScheduler(rig.Main, rig.Catalog, rig.Store, HelpPack.Embedded, rig.Ui, rig.Time);
        var backend = new AppHelpBackend(rig.Store, rig.Catalog, tips, rig.Main.Status, HelpPack.Embedded);
        var id = new SettingId("app.help", "coaching");

        EngineResult r = EngineResult.Success;
        backend.Set(id, "false", x => r = x);
        Assert.IsTrue(r.Ok, r.Message);
        Assert.IsFalse(rig.Store.Current.Coaching);
        Assert.AreEqual(JsonValueKind.False, rig.Catalog.ValueOf(id).ValueKind);

        backend.Set(id, "\"yes\"", x => r = x);
        Assert.AreEqual(EngineStatus.TypeMismatch, r.Status);
        backend.Set(id, "{", x => r = x);
        Assert.AreEqual(EngineStatus.TypeMismatch, r.Status);
        backend.Set(new SettingId("app.help", "other"), "true", x => r = x);
        Assert.AreEqual(EngineStatus.NotFound, r.Status);
        Assert.IsFalse(rig.Store.Current.Coaching, "a refused value changes nothing");

        backend.Set(id, "true", x => r = x);
        Assert.IsTrue(rig.Store.Current.Coaching);
        Assert.AreEqual(JsonValueKind.True, rig.Catalog.ValueOf(id).ValueKind);
    }
}

[TestClass]
public class AppBackendRouterTests
{
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void DispatchesByOwner()
    {
        var display = new RecordingBackend();
        var help = new RecordingBackend();
        var router = new AppBackendRouter();
        router.Register("app.display", display);
        router.Register("app.help", help);

        var r = new EngineResult(EngineStatus.Rejected, "unset");
        router.Set(new SettingId("app.display", "glow"), "true", x => r = x);
        Assert.IsTrue(r.Ok);
        router.Set(new SettingId("app.help", "coaching"), "false", x => r = x);
        Assert.IsTrue(r.Ok);
        Assert.IsTrue(router.InvokeAsync(new SettingId("app.help", "resetTips")).Result.Ok);

        CollectionAssert.AreEqual((string[])["set app.display/glow true"], display.Calls);
        CollectionAssert.AreEqual((string[])["set app.help/coaching false", "invoke app.help/resetTips"], help.Calls);

        router.Set(new SettingId("app.other", "x"), "1", x => r = x);
        Assert.AreEqual(EngineStatus.NotFound, r.Status);
        Assert.AreEqual(EngineStatus.NotFound, router.InvokeAsync(new SettingId("app.other", "x")).Result.Status);
        Assert.HasCount(1, display.Calls);
        Assert.HasCount(2, help.Calls);
    }

    private sealed class RecordingBackend : ISettingBackend
    {
        public List<string> Calls { get; } = [];

        public void Set(SettingId id, string json, Action<EngineResult> done)
        {
            Calls.Add($"set {id} {json}");
            done(EngineResult.Success);
        }

        public Task<EngineResult> InvokeAsync(SettingId id)
        {
            Calls.Add($"invoke {id}");
            return Task.FromResult(EngineResult.Success);
        }
    }
}
