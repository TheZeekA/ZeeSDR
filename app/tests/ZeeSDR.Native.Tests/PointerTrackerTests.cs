// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Native.Render;

namespace ZeeSDR.Native.Tests;

/// <summary>The waterfall view's pointer bookkeeping: open presses, touch contacts (pinch vs one finger) and the clock.</summary>
[TestClass]
public class PointerTrackerTests
{
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void OneFingerStaysOnThePointerPath()
    {
        var t = new PointerTracker();
        Assert.IsFalse(t.TouchDown(1), "one finger starts no gesture");
        Assert.IsFalse(t.InGesture);
        Assert.IsFalse(t.ForwardManipulation, "a one-finger manipulation delta is ignored: the finger drags VFOs, the splitter or pans");
        Assert.IsTrue(t.ForwardsTouchPointer, "its pointer events reach the renderer");
        t.TouchUp(1);
        Assert.AreEqual(0, t.TouchContacts);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SecondFingerStartsAGestureUntilAllFingersLift()
    {
        var t = new PointerTracker();
        t.TouchDown(1);
        t.NotePress(1, PointerDeviceKind.Touch);
        t.NotePress(9, PointerDeviceKind.Mouse);
        Assert.IsTrue(t.TouchDown(2), "the second contact starts the gesture");
        Assert.IsTrue(t.InGesture);
        Assert.IsTrue(t.ForwardManipulation);
        Assert.IsFalse(t.ForwardsTouchPointer);
        Assert.IsFalse(t.TouchDown(3), "a third finger does not start it again");

        // The open touch press is cancelled once; the mouse press is left alone.
        CollectionAssert.AreEqual(new[] { (1u, PointerDeviceKind.Touch) }, t.TakeOpenPresses(touchOnly: true).ToArray());
        Assert.IsEmpty(t.TakeOpenPresses(touchOnly: true));
        Assert.IsTrue(t.EndPress(9));

        t.TouchUp(3);
        t.TouchUp(2);
        Assert.AreEqual(1, t.TouchContacts);
        Assert.IsTrue(t.InGesture, "the last finger of a pinch does not turn into a drag");
        Assert.IsFalse(t.ForwardManipulation, "nor does it keep panning through the manipulation");
        Assert.IsFalse(t.ForwardsTouchPointer);
        t.TouchUp(1);
        Assert.IsFalse(t.InGesture);
        Assert.IsTrue(t.ForwardsTouchPointer);
        t.TouchUp(1); // an extra lift (capture lost after release) is harmless
        Assert.AreEqual(0, t.TouchContacts);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void OpenPressesKeepTheirDevice()
    {
        var t = new PointerTracker();
        t.NotePress(4, PointerDeviceKind.Pen);
        t.NotePress(5, PointerDeviceKind.Touch);
        Assert.IsFalse(t.EndPress(6));
        (uint, PointerDeviceKind)[] all = [.. t.TakeOpenPresses(touchOnly: false).OrderBy(p => p.Id)];
        CollectionAssert.AreEqual(new[] { (4u, PointerDeviceKind.Pen), (5u, PointerDeviceKind.Touch) }, all);
        Assert.IsFalse(t.EndPress(4), "taken presses are closed");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SyntheticTimestampsFollowThePointerClock()
    {
        var t = new PointerTracker();
        t.Seen(5_000_000);
        ulong a = t.SyntheticTimestamp();
        Assert.IsGreaterThan(5_000_000ul, a);
        Assert.IsLessThan(5_000_010ul, a, "on the pointer clock, not another one");
        ulong b = t.SyntheticTimestamp();
        Assert.IsGreaterThan(a, b, "monotonic");
        t.Seen(4_000_000); // an older stamp never moves the clock back
        ulong c = t.SyntheticTimestamp();
        Assert.IsGreaterThan(b, c);
        Assert.AreEqual(c, t.Stamp(5_000_001), "a real event stamped before a synthetic one is sent no earlier");
        Assert.AreEqual(9_000_000ul, t.Stamp(9_000_000));
    }
}
