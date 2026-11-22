// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Text;

namespace ZeeSDR.Shell.Satellites;

/// <summary>How old the orbit data is (plan D7). The age is that of the newest orbit epoch in use.</summary>
public enum StalenessLevel
{
    /// <summary>3 days or less.</summary>
    Fresh,

    /// <summary>Up to 7 days.</summary>
    Ageing,

    /// <summary>Up to 14 days: a notice.</summary>
    Old,

    /// <summary>More than 14 days: a warning.</summary>
    VeryOld,
}

/// <summary>The result of <see cref="Staleness.Assess"/>.</summary>
public sealed record StalenessInfo(StalenessLevel Level, int AgeDays, bool ClockLooksWrong, DateTime? NewestEpochUtc);

/// <summary>Decides how old the data is, and says so in plain words (from the help pack).</summary>
public static class Staleness
{
    public const double FreshDays = 3;
    public const double AgeingDays = 7;
    public const double OldDays = 14;

    /// <summary>
    /// <paramref name="newestEpochUtc"/> null means no data at all (very old). The clock looks wrong (D11) in the one case the shell
    /// can know: the data's snapshot date is later than the PC's date.
    /// </summary>
    public static StalenessInfo Assess(DateTime? newestEpochUtc, DateTime? snapshotDateUtc, DateTimeOffset now)
    {
        bool clock = snapshotDateUtc is { } s && now.UtcDateTime.Date < s.Date;
        if (newestEpochUtc is not { } epoch)
        {
            return new StalenessInfo(StalenessLevel.VeryOld, int.MaxValue, clock, null);
        }

        double days = Math.Max(0, (now.UtcDateTime - epoch).TotalDays);
        StalenessLevel level = days <= FreshDays ? StalenessLevel.Fresh : days <= AgeingDays ? StalenessLevel.Ageing : days <= OldDays ? StalenessLevel.Old : StalenessLevel.VeryOld;
        return new StalenessInfo(level, (int)Math.Floor(days), clock, epoch);
    }

    /// <summary>"Satellite data from 20 Nov 2026 (2 days old)", or the no-data sentence.</summary>
    public static string Banner(StalenessInfo info, HelpPack help, IFormatProvider? culture = null)
    {
        ArgumentNullException.ThrowIfNull(info);
        ArgumentNullException.ThrowIfNull(help);
        IFormatProvider fmt = culture ?? UiFormat.Culture;
        if (info.NewestEpochUtc is not { } epoch)
        {
            return help.Text(HelpKeys.SatellitesNoData);
        }

        string age = info.AgeDays switch
        {
            0 => help.Text(HelpKeys.SatellitesAgeToday),
            1 => help.Text(HelpKeys.SatellitesAgeOne),
            _ => TextTemplate.Fill(help.Text(HelpKeys.SatellitesAgeMany), ("n", info.AgeDays.ToString(fmt))),
        };
        return TextTemplate.Fill(help.Text(HelpKeys.SatellitesBanner), ("date", epoch.ToString("d MMM yyyy", fmt)), ("age", age));
    }

    /// <summary>The notice or warning for old data, or null when the data is fresh enough.</summary>
    public static string? Notice(StalenessInfo info, HelpPack help)
    {
        ArgumentNullException.ThrowIfNull(info);
        ArgumentNullException.ThrowIfNull(help);
        return info.Level switch
        {
            StalenessLevel.Old => help.Text(HelpKeys.SatellitesStaleNotice),
            StalenessLevel.VeryOld => help.Text(HelpKeys.SatellitesStaleWarning),
            _ => null,
        };
    }

    /// <summary>The clock sentence, or null.</summary>
    public static string? ClockWarning(StalenessInfo info, HelpPack help) =>
        info.ClockLooksWrong ? help.Text(HelpKeys.SatellitesClockWrong) : null;
}
