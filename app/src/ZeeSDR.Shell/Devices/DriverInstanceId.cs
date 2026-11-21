// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Devices;

/// <summary>
/// The instance-id syntax the driver helper accepts (R1), mirrored from <c>helper_logic.cpp</c> <c>isSafeInstanceId</c>:
/// <c>^USB\\VID_[0-9A-F]{4}&amp;PID_[0-9A-F]{4}&amp;MI_00\\[A-Za-z0-9&amp;_.#{}-]{1,160}$</c>, ASCII case-insensitive, with
/// no <c>..</c>. <c>&amp;MI_00</c> is required, so the composite parent's id is refused before any launch. Written as
/// code rather than a <see cref="System.Text.RegularExpressions.Regex"/> so case folding is ASCII-only, exactly like the
/// helper (a .NET case-insensitive regex also matches characters such as the Kelvin sign).
/// </summary>
public static class DriverInstanceId
{
    private const string UsbVidPrefix = "USB\\VID_";
    private const string PidPart = "&PID_";
    private const string Mi00 = "&MI_00";
    private const int VidPidLength = 21; // "USB\VID_vvvv&PID_pppp"
    private const int MaxInstancePart = 160;

    /// <summary>True when <paramref name="id"/> is a safe RTL-SDR interface-0 instance id to pass to the helper.</summary>
    public static bool IsSafe(string? id)
    {
        if (id is null || ParseVidPid(id) is null)
        {
            return false;
        }

        ReadOnlySpan<char> rest = id.AsSpan(VidPidLength);
        if (!StartsWithIgnoreCase(rest, Mi00))
        {
            return false;
        }

        rest = rest[Mi00.Length..];
        if (rest.IsEmpty || rest[0] != '\\')
        {
            return false;
        }

        rest = rest[1..];
        if (rest.IsEmpty || rest.Length > MaxInstancePart)
        {
            return false;
        }

        foreach (char c in rest)
        {
            if (!IsInstanceChar(c))
            {
                return false;
            }
        }

        return !id.Contains("..", StringComparison.Ordinal);
    }

    /// <summary>
    /// The VID and PID of an id that starts <c>USB\VID_vvvv&amp;PID_pppp</c> followed by nothing, <c>&amp;</c> or
    /// <c>\</c>; null otherwise (helper <c>parseVidPid</c>).
    /// </summary>
    internal static (ushort Vid, ushort Pid)? ParseVidPid(ReadOnlySpan<char> id)
    {
        if (id.Length < VidPidLength || !StartsWithIgnoreCase(id, UsbVidPrefix))
        {
            return null;
        }

        ushort? vid = Hex4(id.Slice(8, 4));
        if (vid is null || !EqualsIgnoreCase(id.Slice(12, PidPart.Length), PidPart))
        {
            return null;
        }

        ushort? pid = Hex4(id.Slice(17, 4));
        if (pid is null)
        {
            return null;
        }

        if (id.Length > VidPidLength && id[VidPidLength] != '&' && id[VidPidLength] != '\\')
        {
            return null;
        }

        return (vid.Value, pid.Value);
    }

    /// <summary>The length of <c>USB\VID_vvvv&amp;PID_pppp</c>.</summary>
    internal static int VidPidPrefixLength => VidPidLength;

    /// <summary>ASCII-only case-insensitive equality (helper <c>equalsIgnoreCase</c>).</summary>
    internal static bool EqualsIgnoreCase(ReadOnlySpan<char> a, ReadOnlySpan<char> b)
    {
        if (a.Length != b.Length)
        {
            return false;
        }

        for (int i = 0; i < a.Length; i++)
        {
            if (FoldAscii(a[i]) != FoldAscii(b[i]))
            {
                return false;
            }
        }

        return true;
    }

    internal static bool StartsWithIgnoreCase(ReadOnlySpan<char> s, ReadOnlySpan<char> prefix) =>
        s.Length >= prefix.Length && EqualsIgnoreCase(s[..prefix.Length], prefix);

    private static char FoldAscii(char c) => c is >= 'a' and <= 'z' ? (char)(c - ('a' - 'A')) : c;

    private static ushort? Hex4(ReadOnlySpan<char> s)
    {
        if (s.Length != 4)
        {
            return null;
        }

        int v = 0;
        foreach (char c in s)
        {
            int h = c switch
            {
                >= '0' and <= '9' => c - '0',
                >= 'a' and <= 'f' => c - 'a' + 10,
                >= 'A' and <= 'F' => c - 'A' + 10,
                _ => -1,
            };
            if (h < 0)
            {
                return null;
            }

            v = (v << 4) | h;
        }

        return (ushort)v;
    }

    private static bool IsInstanceChar(char c) =>
        c is (>= 'A' and <= 'Z') or (>= 'a' and <= 'z') or (>= '0' and <= '9') or '&' or '_' or '.' or '#' or '{' or '}' or '-';
}
