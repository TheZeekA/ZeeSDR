// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using System.Text.Json.Serialization;
using System.Text.RegularExpressions;
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.Shell.Storage;

/// <summary>The saved window position and size (device-independent pixels). <c>WindowPlacement</c> (Task 12) fits it to a visible display.</summary>
public sealed record WindowPlacementData(double X, double Y, double Width, double Height, bool Maximized);

/// <summary>A setting the user pinned into Simple mode.</summary>
public sealed record PinnedSetting(string Owner, string Key);

/// <summary>The contents of <c>shell.json</c>. Values read from disk are untrusted: the store calls <see cref="Sanitize"/>.</summary>
public sealed partial class AppSettings
{
    public const double DefaultSidePanelWidth = 320;
    public const double MinSidePanelWidth = 240;
    public const double MaxSidePanelWidth = 520;
    public const double MinWindowWidth = 400;
    public const double MinWindowHeight = 300;
    public const double DefaultDecoderPaneHeight = 240;
    public const double MinDecoderPaneHeight = 120;
    public const double MaxDecoderPaneHeight = 600;

    /// <summary>The most coaching rules kept in <see cref="CoachingMuted"/> (P15).</summary>
    public const int MaxCoachingMuted = 16;

    private const int MaxListItems = 1024;

    public int Version { get; set; } = 1;

    public WindowPlacementData? Window { get; set; }

    public double SidePanelWidth { get; set; } = DefaultSidePanelWidth;

    public bool SidePanelOpen { get; set; } = true;

    public List<string> SectionOrder { get; set; } = [];

    /// <summary>Kept so older files still load; sections now always start collapsed and this is no longer read or written.</summary>
    public Dictionary<string, bool> SectionExpanded { get; set; } = [];

    public List<PinnedSetting> Pins { get; set; } = [];

    /// <summary>The <c>app.display</c> values. The band plan is <c>Display.BandPlan</c>.</summary>
    public DisplayPrefs Display { get; set; } = new();

    public bool FirstRunCompleted { get; set; }

    public List<string> TipsSeen { get; set; } = [];

    /// <summary>The id of the preset applied last (P15), or null. It must match <c>[a-z0-9-]{1,64}</c>.</summary>
    public string? LastPreset { get; set; }

    /// <summary>Whether live coaching runs (<c>app.help/coaching</c>, P5).</summary>
    public bool Coaching { get; set; } = true;

    /// <summary>The user set the scan range by hand (then a scan never moves it to the preset's band; owner bug, beta.5).</summary>
    public bool ScannerRangeByHand { get; set; }

    /// <summary>The coaching rules muted with "Don't show this again" (<c>CoachRules</c> ids; distinct, at most 16).</summary>
    public List<string> CoachingMuted { get; set; } = [];

    /// <summary>The starter-list offer of the empty Bookmarks section was dismissed or used (Phase 3a P15).</summary>
    public bool StarterListsOffered { get; set; }

    /// <summary>The pager notice was accepted with "I understand" (Phase 4a P4); the self-test never sets it (I5).</summary>
    public bool PagerNoticeAccepted { get; set; }

    /// <summary><c>app.decoders/followRadio</c>: decoders follow the frequency you listen to (P12).</summary>
    public bool DecodersFollowRadio { get; set; } = true;

    /// <summary><c>app.decoders/autoSavePictures</c>: finished decoder pictures (Meteor, SSTV) are saved as PNG files (Phase 4b).</summary>
    public bool AutoSavePictures { get; set; } = true;

    /// <summary><c>app.decoders/picturesFolder</c>: where pictures go; empty means <c>%USERPROFILE%\ZeeSDR Recordings\Pictures</c> (Phase 4b).</summary>
    public string PicturesFolder { get; set; } = "";

    /// <summary>The APRS notice was accepted with "I understand" (Phase 4b Q8); the self-test never sets it (4a I5).</summary>
    public bool AprsNoticeAccepted { get; set; }

    /// <summary><c>app.signals/snapClicks</c>: a double-click near a found signal tunes to its centre (Phase 5a P16).</summary>
    public bool SignalsSnapClicks { get; set; } = true;

    /// <summary><c>app.signals/showOnWaterfall</c>: found signals are marked on the waterfall (Phase 5a P16).</summary>
    public bool SignalsShowOnWaterfall { get; set; } = true;

    /// <summary>
    /// <c>app.satellites</c> latitude in degrees, rounded to 2 decimals, or null when not set (Phase 4c D8). Private data: never logged,
    /// never sent anywhere. The location counts as set only when latitude and longitude are both present.
    /// </summary>
    public double? SatelliteLatitude { get; set; }

    /// <summary><c>app.satellites</c> longitude in degrees, rounded to 2 decimals, or null (see <see cref="SatelliteLatitude"/>).</summary>
    public double? SatelliteLongitude { get; set; }

    /// <summary><c>app.satellites/minElevation</c>: the lowest pass worth listing, in degrees above the horizon (0–60, default 10).</summary>
    public int SatelliteMinElevation { get; set; } = DefaultSatelliteMinElevation;

    /// <summary><c>app.satellites/passHours</c>: how far ahead passes are listed (12, 24 or 48; default 24).</summary>
    public int SatellitePassHours { get; set; } = 24;

    /// <summary><c>app.satellites/showUtc</c>: pass times in UTC instead of local time.</summary>
    public bool SatelliteShowUtc { get; set; }

    public const int DefaultSatelliteMinElevation = 10;

    /// <summary>The decoder output pane's height under the waterfall (Phase 4a P7), 120–600 DIP.</summary>
    public double DecoderPaneHeight { get; set; } = DefaultDecoderPaneHeight;

    /// <summary>Keys this version does not know (a newer ZeeSDR wrote them). They are written back unchanged.</summary>
    [JsonExtensionData]
    public Dictionary<string, JsonElement>? Extra { get; set; }

    /// <summary>Forces every value into a valid range (P26). Safe to call repeatedly.</summary>
    public void Sanitize()
    {
        if (Version < 1)
        {
            Version = 1;
        }

        Display = (Display ?? DisplayPrefs.Default).Clamped();
        SidePanelWidth = double.IsFinite(SidePanelWidth) ? Math.Clamp(SidePanelWidth, MinSidePanelWidth, MaxSidePanelWidth) : DefaultSidePanelWidth;
        DecoderPaneHeight = double.IsFinite(DecoderPaneHeight) ? Math.Clamp(DecoderPaneHeight, MinDecoderPaneHeight, MaxDecoderPaneHeight) : DefaultDecoderPaneHeight;
        if (Window is { } w && !(double.IsFinite(w.X) && double.IsFinite(w.Y) && double.IsFinite(w.Width) && double.IsFinite(w.Height)
            && w.Width >= MinWindowWidth && w.Height >= MinWindowHeight))
        {
            Window = null;
        }

        SatelliteMinElevation = Math.Clamp(SatelliteMinElevation, 0, 60);
        SatellitePassHours = SatellitePassHours is 12 or 24 or 48 ? SatellitePassHours : 24;
        SatelliteLatitude = SatelliteLatitude is { } la && double.IsFinite(la) && Math.Abs(la) <= 90 ? ZeeSDR.Shell.Satellites.ObserverLocation.Round(la) : null;
        SatelliteLongitude = SatelliteLongitude is { } lo && double.IsFinite(lo) && Math.Abs(lo) <= 180 ? ZeeSDR.Shell.Satellites.ObserverLocation.Round(lo) : null;
        SectionOrder = Distinct(SectionOrder);
        TipsSeen = Distinct(TipsSeen);
        CoachingMuted = Distinct(CoachingMuted).Take(MaxCoachingMuted).ToList();
        PicturesFolder = PicturesFolder is not null && Settings.FolderPath.Problem(PicturesFolder) is null ? PicturesFolder : "";
        LastPreset = LastPreset is not null && PresetId().IsMatch(LastPreset) ? LastPreset : null;
        SectionExpanded = SectionExpanded is null ? [] : SectionExpanded.Take(MaxListItems).ToDictionary(kv => kv.Key, kv => kv.Value, StringComparer.Ordinal);
        var pins = new List<PinnedSetting>();
        var seen = new HashSet<PinnedSetting>();
        foreach (PinnedSetting? p in Pins ?? [])
        {
            if (p is not null && !string.IsNullOrEmpty(p.Owner) && !string.IsNullOrEmpty(p.Key) && pins.Count < MaxListItems && seen.Add(p))
            {
                pins.Add(p);
            }
        }

        Pins = pins;
    }

    private static List<string> Distinct(List<string>? list) =>
        (list ?? []).Where(s => !string.IsNullOrEmpty(s)).Distinct(StringComparer.Ordinal).Take(MaxListItems).ToList();

    [GeneratedRegex(@"^[a-z0-9-]{1,64}\z", RegexOptions.CultureInvariant)]
    private static partial Regex PresetId();
}

/// <summary>Source-generated (reflection-free) JSON metadata for <c>shell.json</c>.</summary>
[JsonSourceGenerationOptions(
    PropertyNamingPolicy = JsonKnownNamingPolicy.CamelCase,
    WriteIndented = true,
    NumberHandling = JsonNumberHandling.Strict,
    DefaultIgnoreCondition = JsonIgnoreCondition.WhenWritingNull)]
[JsonSerializable(typeof(AppSettings))]
internal sealed partial class StorageJsonContext : JsonSerializerContext
{
}
