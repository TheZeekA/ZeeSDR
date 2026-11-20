// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell;

/// <summary>
/// The app's version from its <c>InformationalVersion</c>, <c>&lt;semver&gt;+&lt;commit&gt;</c> in packaged builds (5a P14).
/// The commit is 7 to 40 hex digits, shown as its first 12 in lower case (ruling M5); anything else after the <c>+</c>
/// is no commit (a development build).
/// </summary>
public sealed record AppVersion(string SemVer, string? Commit)
{
    /// <summary>The most commit digits shown.</summary>
    public const int ShownDigits = 12;

    public static AppVersion Parse(string? informational)
    {
        string s = (informational ?? "").Trim();
        if (s.Length == 0)
        {
            return new AppVersion("unknown", null);
        }

        int plus = s.IndexOf('+', StringComparison.Ordinal);
        if (plus < 0)
        {
            return new AppVersion(s, null);
        }

        string semver = s[..plus];
        string meta = s[(plus + 1)..];
        bool hex = meta.Length is >= 7 and <= 40 && meta.All(char.IsAsciiHexDigit);
        return new AppVersion(semver.Length == 0 ? "unknown" : semver,
            hex ? meta[..Math.Min(ShownDigits, meta.Length)].ToLowerInvariant() : null);
    }

    public override string ToString() => Commit is null ? SemVer : SemVer + "+" + Commit;
}
