// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Native.Render;

/// <summary>
/// The waterfall view's pointer bookkeeping. Pure, so it is tested without a window.
/// <list type="bullet">
/// <item>Open left presses, each with its device, so a synthetic CANCEL (capture or focus lost, a pinch taking over)
/// reports the real device.</item>
/// <item>Touch contacts: one finger stays on the pointer path (pan with inertia, VFO and edge drags, the splitter,
/// double-tap). A second finger starts a gesture: the open touch presses are cancelled and the pinch / two-finger pan
/// goes through the manipulation. The gesture lasts until every finger has lifted, so the last finger of a pinch
/// never turns into a drag.</item>
/// <item>The pointer clock: synthetic events are stamped just after the newest real timestamp, so <c>time_us</c> stays
/// monotonic on one clock.</item>
/// </list>
/// Single-threaded (the UI thread).
/// </summary>
public sealed class PointerTracker
{
    private readonly Dictionary<uint, PointerDeviceKind> presses = [];
    private readonly HashSet<uint> touches = [];
    private ulong lastTimestamp;

    /// <summary>Touch contacts currently down.</summary>
    public int TouchContacts => touches.Count;

    /// <summary>A multi-touch gesture runs: from the second finger down until the last finger up.</summary>
    public bool InGesture { get; private set; }

    /// <summary>Manipulation deltas reach the renderer only while two or more fingers are down in a gesture.</summary>
    public bool ForwardManipulation => InGesture && touches.Count >= 2;

    /// <summary>Touch pointer events reach the renderer only outside a gesture.</summary>
    public bool ForwardsTouchPointer => !InGesture;

    /// <summary>A touch contact went down. True when it starts the gesture (the caller then cancels the open touch presses).</summary>
    public bool TouchDown(uint id)
    {
        touches.Add(id);
        if (!InGesture && touches.Count >= 2)
        {
            InGesture = true;
            return true;
        }

        return false;
    }

    /// <summary>A touch contact lifted, was cancelled or lost its capture (repeats are harmless).</summary>
    public void TouchUp(uint id)
    {
        touches.Remove(id);
        if (touches.Count == 0)
        {
            InGesture = false;
        }
    }

    /// <summary>A left press (mouse left button, pen tip or finger) is open on <paramref name="id"/>.</summary>
    public void NotePress(uint id, PointerDeviceKind device) => presses[id] = device;

    /// <summary>Closes the press on <paramref name="id"/>; true if one was open.</summary>
    public bool EndPress(uint id) => presses.Remove(id);

    /// <summary>Closes and returns the open presses (only the touch ones when <paramref name="touchOnly"/>).</summary>
    public IReadOnlyList<(uint Id, PointerDeviceKind Device)> TakeOpenPresses(bool touchOnly)
    {
        var taken = new List<(uint Id, PointerDeviceKind Device)>();
        foreach (KeyValuePair<uint, PointerDeviceKind> p in presses)
        {
            if (!touchOnly || p.Value == PointerDeviceKind.Touch)
            {
                taken.Add((p.Key, p.Value));
            }
        }

        foreach ((uint id, _) in taken)
        {
            presses.Remove(id);
        }

        return taken;
    }

    /// <summary>A real pointer timestamp (µs) was seen.</summary>
    public void Seen(ulong timestampUs) => lastTimestamp = Math.Max(lastTimestamp, timestampUs);

    /// <summary>The timestamp to send for a real event: its own, or the newest sent if that is later (never backwards).</summary>
    public ulong Stamp(ulong timestampUs)
    {
        Seen(timestampUs);
        return lastTimestamp;
    }

    /// <summary>A timestamp for a synthetic event: just after the newest one, on the pointer clock.</summary>
    public ulong SyntheticTimestamp() => ++lastTimestamp;
}
