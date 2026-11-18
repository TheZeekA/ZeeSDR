// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Palette;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class PaletteViewModelTests
{
    public TestContext TestContext { get; set; } = null!;

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void EnterExecutesAndCloses()
    {
        bool openDuringExecute = true;
        int runs = 0;
        PaletteViewModel? vm = null;
        PaletteAction[] actions =
        [
            new("Alpha thing", "a", () => Task.CompletedTask),
            new("Beta thing", "b", () => { runs++; openDuringExecute = vm!.IsOpen; return Task.CompletedTask; }),
        ];
        using var rig = new PaletteProviderTests.PaletteRig(TestContext, actions);
        vm = new PaletteViewModel(rig.Provider);
        vm.Open();
        Assert.IsTrue(vm.IsOpen);
        vm.Query = "beta thing";
        Assert.AreEqual("Beta thing", vm.Results[0].Title);
        Assert.AreEqual(0, vm.SelectedIndex);

        rig.Main.Complete(vm.ExecuteSelectedAsync());

        Assert.AreEqual(1, runs);
        Assert.IsFalse(openDuringExecute, "the palette closes before the action runs");
        Assert.IsFalse(vm.IsOpen);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ArrowsWrap()
    {
        using var rig = new PaletteProviderTests.PaletteRig(TestContext);
        var vm = new PaletteViewModel(rig.Provider);
        vm.Open();
        Assert.HasCount(3, vm.Results);
        vm.MoveSelection(-1);
        Assert.AreEqual(2, vm.SelectedIndex);
        vm.MoveSelection(1);
        Assert.AreEqual(0, vm.SelectedIndex);
        vm.MoveSelection(1);
        vm.MoveSelection(1);
        Assert.AreEqual(2, vm.SelectedIndex);
        vm.MoveSelection(7);
        Assert.AreEqual(0, vm.SelectedIndex);
        vm.Query = "xyzzy";
        Assert.IsEmpty(vm.Results);
        vm.MoveSelection(1);
        Assert.AreEqual(-1, vm.SelectedIndex);
        rig.Main.Complete(vm.ExecuteSelectedAsync());
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void AdvancedSettingInSimpleRequestsAdvancedReveal()
    {
        using var rig = new PaletteProviderTests.PaletteRig(TestContext);
        Assert.AreEqual(Tier.Simple, rig.Main.Panel.Tier);
        SettingViewModel? advanced = null, revealed = null;
        rig.Main.Panel.AdvancedRevealRequested += r => advanced = r;
        rig.Main.Panel.RevealRequested += r => revealed = r;
        var vm = new PaletteViewModel(rig.Provider);
        vm.Open();
        vm.Query = "fft size";
        Assert.AreEqual("FFT size", vm.Results[0].Title);

        rig.Main.Complete(vm.ExecuteSelectedAsync());

        Assert.AreEqual(new SettingId("core", "fft.size"), advanced?.Id);
        Assert.IsNull(revealed);

        // A simple setting is revealed directly.
        vm.Open();
        vm.Query = "squelch";
        vm.SelectedIndex = vm.Results.ToList().FindIndex(i => i.Title == "Squelch");
        rig.Main.Complete(vm.ExecuteSelectedAsync());
        Assert.IsNotNull(revealed);
        Assert.AreEqual("Squelch", revealed.Label);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ThrowingActionDoesNotEscape()
    {
        PaletteAction[] actions = [new("Boom", "", () => throw new InvalidOperationException("x"))];
        using var rig = new PaletteProviderTests.PaletteRig(TestContext, actions);
        var vm = new PaletteViewModel(rig.Provider);
        vm.Open();
        rig.Main.Complete(vm.ExecuteSelectedAsync());
        Assert.IsFalse(vm.IsOpen);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void OpenResetsTheQuery()
    {
        using var rig = new PaletteProviderTests.PaletteRig(TestContext);
        var vm = new PaletteViewModel(rig.Provider);
        vm.Open();
        vm.Query = "gain";
        vm.Close();
        vm.Open();
        Assert.AreEqual("", vm.Query);
        Assert.HasCount(3, vm.Results);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SecondExecuteDoesNothing()
    {
        int runs = 0;
        PaletteAction[] actions = [new("Once", "", () => { runs++; return Task.CompletedTask; })];
        using var rig = new PaletteProviderTests.PaletteRig(TestContext, actions);
        var vm = new PaletteViewModel(rig.Provider);
        vm.Open();
        rig.Main.Complete(vm.ExecuteSelectedAsync());
        rig.Main.Complete(vm.ExecuteSelectedAsync());
        Assert.AreEqual(1, runs);
        Assert.AreEqual(-1, vm.SelectedIndex);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void CancelledActionDoesNotEscape()
    {
        PaletteAction[] actions = [new("Cancel", "", () => throw new OperationCanceledException())];
        using var rig = new PaletteProviderTests.PaletteRig(TestContext, actions);
        var vm = new PaletteViewModel(rig.Provider);
        vm.Open();
        rig.Main.Complete(vm.ExecuteSelectedAsync());
        Assert.IsFalse(vm.IsOpen);
    }
}
