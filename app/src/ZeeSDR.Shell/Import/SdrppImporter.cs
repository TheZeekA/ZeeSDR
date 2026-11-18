// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text.Json;
using ZeeSDR.Shell.Palette;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.Shell.Import;

/// <summary>
/// Reads an SDR++ settings folder into an <see cref="ImportPlan"/> (the <see cref="SdrppMaps"/> table). The folder is
/// untrusted: every file is read with <see cref="AtomicFile.ReadAllTextBounded"/> (4 MiB) and parsed with a depth limit of
/// 64; a link (any reparse point) is never followed; only the files and keys of the table are read, and only inside the
/// folder (<c>res</c> is always <c>&lt;folder&gt;\res</c>). Every value is checked against the settings schema before it
/// is offered. A bad file or value becomes a warning; nothing here throws for content.
/// </summary>
/// <remarks>Synchronous and blocking: callers run it on the thread pool (<c>Task.Run</c>).</remarks>
public class SdrppImporter
{
    /// <summary>The most band-plan files read from <c>res\bandplans</c>.</summary>
    public const int MaxBandPlanFiles = 256;

    /// <summary>The most colormap files read from <c>res\colormaps</c>.</summary>
    public const int MaxColormapFiles = 64;

    /// <summary>The warning for a folder without <c>config.json</c>.</summary>
    public const string NotSdrppWarning = "This folder has no config.json, so it isn't an SDR++ settings folder.";

    public virtual ImportPlan Read(string folder, ImportTargets targets)
    {
        ArgumentNullException.ThrowIfNull(targets);
        return new Reader(folder ?? "", targets).Run();
    }

    /// <summary>One read of one folder.</summary>
    private sealed class Reader(string folder, ImportTargets targets)
    {
        private const string Config = "config.json";
        private const string RadioConfig = "radio_config.json";
        private const string RtlConfig = "rtl_sdr_config.json";
        private const string AudioConfig = "audio_sink_config.json";
        private const string BookmarksConfig = "frequency_manager_config.json";
        private const int MaxWarnings = 200;
        private const int MaxLists = 256;
        private const int MaxNameLength = 200;
        private const int MaxPaletteNameLength = 100;
        private const int MaxListedFiles = 4096;
        private const long MaxBandPlanChars = 64L << 20;

        private static readonly JsonDocumentOptions Options = new() { MaxDepth = SchemaParser.MaxDepth };

        private readonly List<ImportOp> ops = [];
        private readonly List<string> warnings = [];
        private readonly HashSet<string> warned = new(StringComparer.Ordinal);
        private readonly List<string> readPaths = [];
        private readonly List<BookmarkList> bookmarks = [];
        private readonly List<(string Name, string Json)> bandPlans = [];
        private readonly List<(string Name, string Json)> palettes = [];
        private string root = "";
        private string rootFinal = "";
        private string radioMode = "";
        private string? source;
        private double? centerHz;
        private string? colorMap;
        private string? paletteName;
        private double? minDb;
        private double? maxDb;
        private string? bandPlanWanted;
        private bool? bandStrip;

        private enum Kind { Missing, Link, File, Directory }

        public ImportPlan Run()
        {
            try
            {
                if (string.IsNullOrWhiteSpace(folder))
                {
                    return NotSdrpp();
                }

                root = Path.TrimEndingDirectorySeparator(Path.GetFullPath(folder));
                rootFinal = ContainedFile.DirectoryFinalPath(root) ?? "";
                if (rootFinal.Length == 0)
                {
                    return NotSdrpp();
                }

                if (Probe(Config, warnLink: true) == Kind.Missing)
                {
                    return NotSdrpp();
                }

                ReadFile(Config, ReadConfig);
                ReadFile(RadioConfig, ReadRadio);
                ReadFile(RtlConfig, ReadRtl);
                ReadFile(AudioConfig, ReadAudio);
                ReadFile(BookmarksConfig, ReadBookmarks);
                ReadResources();
                ResolveDisplay();
            }
#pragma warning disable CA1031 // The folder is untrusted: whatever goes wrong, the user gets what was read so far and a warning.
            catch (Exception e)
#pragma warning restore CA1031
            {
                if (root.Length == 0)
                {
                    return NotSdrpp();
                }

                Warn($"ZeeSDR stopped reading this folder early ({e.GetType().Name}).");
            }

            var patch = new DisplayPrefsPatch(paletteName, minDb, maxDb, bandPlanWanted, bandStrip);
            return new ImportPlan
            {
                IsSdrppFolder = true,
                Ops = [.. ops],
                Bookmarks = [.. bookmarks],
                BandPlans = [.. bandPlans],
                Palettes = [.. palettes],
                Display = patch.Count > 0 ? patch : null,
                Warnings = [.. warnings],
                RadioMode = radioMode,
                Source = source,
                CenterHz = centerHz,
                ReadPaths = [.. readPaths],
            };
        }

        private static double? Num(JsonElement v) =>
            v.ValueKind == JsonValueKind.Number && v.TryGetDouble(out double x) && double.IsFinite(x) ? x : null;

        private static long? Whole(JsonElement v) =>
            Num(v) is double x && x == Math.Floor(x) && Math.Abs(x) < 1e15 ? (long)x : null;

        private static bool? Bool(JsonElement v) => v.ValueKind switch
        {
            JsonValueKind.True => true,
            JsonValueKind.False => false,
            _ => null,
        };

        /// <summary>The string value, or null when it is not a string or not valid text (a lone surrogate escape).</summary>
        private static string? Str(JsonElement v)
        {
            if (v.ValueKind != JsonValueKind.String)
            {
                return null;
            }

            try
            {
                string s = v.GetString()!;
                return FuzzyMatcher.Sanitize(s) == s ? s : null;
            }
            catch (InvalidOperationException)
            {
                return null;
            }
        }

        /// <summary>A property's name with any lone surrogate replaced, or null when it can't be read as text.</summary>
        private static string? NameOf(JsonProperty p)
        {
            try
            {
                return FuzzyMatcher.Sanitize(p.Name);
            }
            catch (InvalidOperationException)
            {
                return null;
            }
        }

        private static bool Prop(JsonElement obj, string key, out JsonElement v)
        {
            v = default;
            return obj.ValueKind == JsonValueKind.Object && obj.TryGetProperty(key, out v);
        }

        /// <summary>Untrusted text as a warning shows it: valid text, at most 80 characters.</summary>
        private static string Show(string s) => FuzzyMatcher.Sanitize(FuzzyMatcher.Cut(s, 80));

        private static string Number(long x) => x.ToString(CultureInfo.InvariantCulture);

        /// <summary>A path inside the folder as a warning shows it: names from a listing may hold lone surrogates or be long.</summary>
        private static string Name(string rel) => FuzzyMatcher.Sanitize(FuzzyMatcher.Cut(rel, 160));

        private static string Clip(string s) => FuzzyMatcher.Cut(s.Trim(), MaxNameLength);

        private ImportPlan NotSdrpp() => new()
        {
            IsSdrppFolder = false,
            Warnings = [NotSdrppWarning],
            ReadPaths = [.. readPaths],
        };

        private void Warn(string message)
        {
            if (warnings.Count < MaxWarnings && warned.Add(message))
            {
                warnings.Add(message);
                if (warnings.Count == MaxWarnings)
                {
                    warnings.Add("There were more problems; only the first ones are listed.");
                }
            }
        }

        /// <summary>What <paramref name="rel"/> (a path inside the folder) is. A link is reported and never looked through.</summary>
        private Kind Probe(string rel, bool warnLink)
        {
            string full = Path.Combine(root, rel);
            try
            {
                FileAttributes a = File.GetAttributes(full);
                if ((a & FileAttributes.ReparsePoint) != 0)
                {
                    if (warnLink)
                    {
                        Warn("skipped a link: " + Name(rel));
                    }

                    return Kind.Link;
                }

                return (a & FileAttributes.Directory) != 0 ? Kind.Directory : Kind.File;
            }
            catch (Exception e) when (e is FileNotFoundException or DirectoryNotFoundException)
            {
                return Kind.Missing;
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException)
            {
                Warn($"{Name(rel)} couldn't be read ({e.GetType().Name}).");
                return Kind.Missing;
            }
        }

        /// <summary>The full path of <paramref name="rel"/>, recorded in <see cref="ImportPlan.ReadPaths"/>; null (and a warning) if it would leave the folder.</summary>
        private string? Open(string rel)
        {
            string full = Path.GetFullPath(Path.Combine(root, rel));
            if (!ContainedFile.IsInside(root, full))
            {
                Warn($"skipped {Show(rel)}: it is outside the folder.");
                return null;
            }

            readPaths.Add(full);
            return full;
        }

        /// <summary>Reads and parses one file; a missing file is silently skipped, anything else wrong is a warning.</summary>
        private void ReadFile(string rel, Action<JsonElement> use)
        {
            Kind kind = Probe(rel, warnLink: true);
            if (kind is Kind.Missing or Kind.Link)
            {
                return;
            }

            if (kind == Kind.Directory)
            {
                Warn($"{Name(rel)} is a folder, not a file, so it was skipped.");
                return;
            }

            using JsonDocument? doc = Parse(rel);
            if (doc is null)
            {
                return;
            }

            if (doc.RootElement.ValueKind != JsonValueKind.Object)
            {
                Warn($"{Name(rel)} doesn't hold SDR++ settings, so it was skipped.");
                return;
            }

            try
            {
                use(doc.RootElement);
            }
#pragma warning disable CA1031 // An untrusted file: whatever is wrong with it costs only that file.
            catch (Exception e)
#pragma warning restore CA1031
            {
                Warn($"{Name(rel)} couldn't be imported ({e.GetType().Name}).");
            }
        }

        private JsonDocument? Parse(string rel)
        {
            if (Text(rel) is not { } text)
            {
                return null;
            }

            try
            {
                return JsonDocument.Parse(text, Options);
            }
            catch (JsonException)
            {
                Warn($"{Name(rel)} isn't valid JSON (or is nested too deeply), so it was skipped.");
                return null;
            }
        }

        private string? Text(string rel)
        {
            if (Open(rel) is not { } full)
            {
                return null;
            }

            try
            {
                using FileStream? fs = ContainedFile.OpenRead(rootFinal, full, rel);
                if (fs is null)
                {
                    Warn("skipped a link: " + Name(rel));
                    return null;
                }

                return AtomicFile.ReadAllTextBounded(fs, Name(Path.GetFileName(rel)));
            }
            catch (InvalidDataException)
            {
                Warn($"{Name(rel)} is larger than 4 MB, so it was skipped.");
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or NotSupportedException or ArgumentException)
            {
                Warn($"{Name(rel)} couldn't be read ({e.GetType().Name}).");
            }

            return null;
        }

        // ---- Values -----------------------------------------------------------------------------------------------

        /// <summary>The descriptor of a settable target, or false with a warning (no such setting, or one an import never writes).</summary>
        private bool Target(SettingId id, string from, out SettingDescriptor d)
        {
            if (targets.Schema.TryGetValue(id, out d!) && !d.ReadOnly &&
                d.Type is SettingType.Bool or SettingType.Int or SettingType.Float or SettingType.Frequency or SettingType.Enum)
            {
                return true;
            }

            Warn($"{from}: ZeeSDR has no matching setting, so it was skipped.");
            return false;
        }

        private void Add(SettingId id, string json, string from, ImportCategory category, string? demod)
        {
            if (!ops.Any(o => o.Target == id && o.Demod == demod))
            {
                ops.Add(new ImportOp(id, json, from, category, demod));
            }
        }

        /// <summary>A value of the descriptor's own type: on/off, integer (rounded), number or choice.</summary>
        private void Same(SettingId id, JsonElement v, string from, ImportCategory category, string? demod = null)
        {
            if (!Target(id, from, out SettingDescriptor d))
            {
                return;
            }

            switch (d.Type)
            {
                case SettingType.Bool:
                    if (Bool(v) is bool b)
                    {
                        Add(id, b ? "true" : "false", from, category, demod);
                    }
                    else
                    {
                        Warn($"{from} isn't on or off, so it was skipped.");
                    }

                    break;
                case SettingType.Int:
                case SettingType.Float:
                case SettingType.Frequency:
                    if (Num(v) is double x)
                    {
                        Add(id, MainViewModel.JsonNumber(d.Type == SettingType.Int ? Math.Round(x) : x), from, category, demod);
                    }
                    else
                    {
                        Warn($"{from} isn't a number, so it was skipped.");
                    }

                    break;
                default:
                    if (Str(v) is string s)
                    {
                        Choice(id, d, s, from, category, demod);
                    }
                    else
                    {
                        Warn($"{from} isn't text, so it was skipped.");
                    }

                    break;
            }
        }

        /// <summary>A choice (enum value) that must be one of the setting's options.</summary>
        private void Choice(SettingId id, string value, string from, ImportCategory category, string? demod = null)
        {
            if (Target(id, from, out SettingDescriptor d))
            {
                Choice(id, d, value, from, category, demod);
            }
        }

        private void Choice(SettingId id, SettingDescriptor d, string value, string from, ImportCategory category, string? demod)
        {
            if (d.Type == SettingType.Enum && d.Options.Any(o => o.Value == value))
            {
                Add(id, MainViewModel.JsonString(value), from, category, demod);
            }
            else
            {
                Warn($"{from} is \"{Show(value)}\", which ZeeSDR doesn't offer, so it was skipped.");
            }
        }

        // ---- Files ------------------------------------------------------------------------------------------------

        private void ReadConfig(JsonElement c)
        {
            if (Prop(c, "frequency", out JsonElement f))
            {
                if (Num(f) is double hz && hz >= 0 && hz <= SdrppMaps.MaxFrequencyHz)
                {
                    centerHz = hz;
                }
                else
                {
                    Warn("config.json frequency isn't a usable frequency, so it was skipped.");
                }
            }

            const string core = SdrppMaps.CoreOwner;
            if (Prop(c, "fftSize", out JsonElement size))
            {
                if (Whole(size) is long n && n > 0)
                {
                    Choice(new SettingId(core, "fft.size"), Number(n), "config.json fftSize", ImportCategory.Display);
                }
                else
                {
                    Warn("config.json fftSize isn't a whole number, so it was skipped.");
                }
            }

            if (Prop(c, "fftRate", out JsonElement rate))
            {
                var id = new SettingId(core, "fft.rate");
                if (Num(rate) is not double r)
                {
                    Warn("config.json fftRate isn't a number, so it was skipped.");
                }
                else if (Target(id, "config.json fftRate", out SettingDescriptor d))
                {
                    double clamped = d.Min < d.Max ? Math.Clamp(r, d.Min, d.Max) : r;
                    Add(id, MainViewModel.JsonNumber(clamped), "config.json fftRate", ImportCategory.Display, null);
                }
            }

            if (Prop(c, "fftWindow", out JsonElement window))
            {
                if (Whole(window) is long w && w >= 0 && w < SdrppMaps.FftWindows.Count)
                {
                    Choice(new SettingId(core, "fft.window"), SdrppMaps.FftWindows[(int)w], "config.json fftWindow", ImportCategory.Display);
                }
                else
                {
                    Warn("config.json fftWindow isn't a window ZeeSDR knows, so it was skipped.");
                }
            }

            if (Prop(c, "centerTuning", out JsonElement centre))
            {
                if (Bool(centre) is bool on)
                {
                    Choice(new SettingId(core, "tuning.mode"), on ? "center" : "normal", "config.json centerTuning", ImportCategory.General);
                }
                else
                {
                    Warn("config.json centerTuning isn't on or off, so it was skipped.");
                }
            }

            if (Prop(c, "source", out JsonElement src))
            {
                if (Str(src) is string name && targets.Sources.Contains(name, StringComparer.Ordinal))
                {
                    source = name;
                }
                else
                {
                    Warn($"config.json source \"{Show(Str(src) ?? "?")}\" isn't one ZeeSDR has, so it was skipped.");
                }
            }

            if (Prop(c, "colorMap", out JsonElement map))
            {
                colorMap = Str(map);
                if (colorMap is null)
                {
                    Warn("config.json colorMap isn't text, so it was skipped.");
                }
            }

            bool hasMin = Prop(c, "min", out JsonElement min);
            bool hasMax = Prop(c, "max", out JsonElement max);
            if (hasMin || hasMax)
            {
                double? lo = hasMin ? Num(min) : null;
                double? hi = hasMax ? Num(max) : null;
                if (lo is double l && hi is double h && Math.Clamp(l, AppDisplaySchema.MinDbLowest, AppDisplaySchema.MinDbHighest) < Math.Clamp(h, AppDisplaySchema.MaxDbLowest, AppDisplaySchema.MaxDbHighest))
                {
                    minDb = Math.Clamp(l, AppDisplaySchema.MinDbLowest, AppDisplaySchema.MinDbHighest);
                    maxDb = Math.Clamp(h, AppDisplaySchema.MaxDbLowest, AppDisplaySchema.MaxDbHighest);
                }
                else
                {
                    Warn("config.json min and max aren't a usable range, so the waterfall levels were skipped.");
                }
            }

            if (Prop(c, "bandPlan", out JsonElement plan))
            {
                bandPlanWanted = Str(plan);
                if (bandPlanWanted is null)
                {
                    Warn("config.json bandPlan isn't text, so it was skipped.");
                }
            }

            if (Prop(c, "bandPlanEnabled", out JsonElement strip))
            {
                bandStrip = Bool(strip);
                if (bandStrip is null)
                {
                    Warn("config.json bandPlanEnabled isn't on or off, so it was skipped.");
                }
            }
        }

        private void ReadRadio(JsonElement c)
        {
            if (!Prop(c, SdrppMaps.RadioOwner, out JsonElement radio) || radio.ValueKind != JsonValueKind.Object)
            {
                Warn("radio_config.json has no settings for the radio, so it was skipped.");
                return;
            }

            if (!Target(new SettingId(SdrppMaps.RadioOwner, "mode"), "radio_config.json Radio", out SettingDescriptor mode))
            {
                return;
            }

            bool Offered(string demod) => mode.Options.Any(o => o.Value == demod);

            if (Prop(radio, "selectedDemodId", out JsonElement selected))
            {
                if (Num(selected) is double i && SdrppMaps.DemodName(i) is { } name && Offered(name))
                {
                    radioMode = name;
                }
                else
                {
                    Warn("radio_config.json selectedDemodId isn't a mode ZeeSDR has, so it was skipped.");
                }
            }

            foreach (string demod in SdrppMaps.Demods)
            {
                if (!Prop(radio, demod, out JsonElement block))
                {
                    continue;
                }

                if (block.ValueKind != JsonValueKind.Object || !Offered(demod))
                {
                    Warn($"radio_config.json Radio.{demod} can't be imported, so it was skipped.");
                    continue;
                }

                foreach (SdrppRadioRow row in SdrppMaps.Radio)
                {
                    if (!Prop(block, row.SdrppKey, out JsonElement v))
                    {
                        continue;
                    }

                    string from = $"radio_config.json Radio.{demod}.{row.SdrppKey}";
                    var id = new SettingId(SdrppMaps.RadioOwner, row.Key);
                    if (row.Values is not { } table)
                    {
                        Same(id, v, from, ImportCategory.Radio, demod);
                    }
                    else if (Str(v) is string s && table.TryGetValue(s, out string? mapped))
                    {
                        Choice(id, mapped, from, ImportCategory.Radio, demod);
                    }
                    else
                    {
                        Warn($"{from} has a value ZeeSDR doesn't know, so it was skipped.");
                    }
                }
            }
        }

        private void ReadRtl(JsonElement c)
        {
            const string file = RtlConfig;
            const string owner = SdrppMaps.RtlOwner;
            if (!Prop(c, "device", out JsonElement dev) || Str(dev) is not string device)
            {
                Warn($"{file} has no selected device, so it was skipped.");
                return;
            }

            var deviceId = new SettingId(owner, "device");
            if (Target(deviceId, $"{file} device", out SettingDescriptor d))
            {
                if (d.Type == SettingType.Enum && d.Options.Any(o => o.Value == device))
                {
                    Add(deviceId, MainViewModel.JsonString(device), $"{file} device", ImportCategory.Source, null);
                }
                else
                {
                    Warn($"{file}: the device \"{Show(device)}\" isn't one ZeeSDR can see now, so ZeeSDR keeps its own choice. Its other settings are still imported.");
                }
            }

            if (!Prop(c, "devices", out JsonElement devices) || !Prop(devices, device, out JsonElement s) || s.ValueKind != JsonValueKind.Object)
            {
                Warn($"{file} has no settings for the selected device, so they were skipped.");
                return;
            }

            if (Prop(s, "sampleRate", out JsonElement rate))
            {
                if (Whole(rate) is long r && r > 0)
                {
                    Choice(new SettingId(owner, "sampleRate"), Number(r), $"{file} sampleRate", ImportCategory.Source);
                }
                else
                {
                    Warn($"{file} sampleRate isn't a whole number, so it was skipped.");
                }
            }

            if (Prop(s, "directSampling", out JsonElement ds))
            {
                if (Whole(ds) is long i && i >= 0 && i < SdrppMaps.DirectSampling.Count)
                {
                    Choice(new SettingId(owner, "directSampling"), SdrppMaps.DirectSampling[(int)i], $"{file} directSampling", ImportCategory.Source);
                }
                else
                {
                    Warn($"{file} directSampling isn't 0, 1 or 2, so it was skipped.");
                }
            }

            foreach (string key in SdrppMaps.RtlSameKeys)
            {
                if (Prop(s, key, out JsonElement v))
                {
                    Same(new SettingId(owner, key), v, $"{file} {key}", ImportCategory.Source);
                }
            }

            if (Prop(s, "tunerAgc", out JsonElement agc))
            {
                if (Bool(agc) is bool on)
                {
                    Choice(new SettingId(owner, "gainMode"), on ? "auto" : "manual", $"{file} tunerAgc", ImportCategory.Source);
                }
                else
                {
                    Warn($"{file} tunerAgc isn't on or off, so it was skipped.");
                }
            }

            ReadRtlGain(s);
        }

        private void ReadRtlGain(JsonElement s)
        {
            const string file = RtlConfig;
            var gainId = new SettingId(SdrppMaps.RtlOwner, "gain");
            if (Prop(s, "gainDb", out JsonElement gainDb))
            {
                if (Num(gainDb) is double db)
                {
                    if (Target(gainId, $"{file} gainDb", out _))
                    {
                        Add(gainId, MainViewModel.JsonNumber(db), $"{file} gainDb", ImportCategory.Source, null);
                    }

                    return;
                }

                Warn($"{file} gainDb isn't a number, so it was skipped.");
            }

            if (Prop(s, "gain", out JsonElement gain))
            {
                if (Whole(gain) is long g && g >= 0 && g < SdrppMaps.RtlGainTenthsDb.Count)
                {
                    if (Target(gainId, $"{file} gain", out _))
                    {
                        Add(gainId, MainViewModel.JsonNumber(SdrppMaps.RtlGainTenthsDb[(int)g] / 10.0), $"{file} gain", ImportCategory.Source, null);
                    }
                }
                else
                {
                    Warn($"{file} gain isn't a step of the RTL-SDR's gain table, so it was skipped.");
                }
            }
        }

        private void ReadAudio(JsonElement c)
        {
            const string file = AudioConfig;
            const string owner = SdrppMaps.AudioOwner;
            if (!Prop(c, "Radio", out JsonElement radio) || radio.ValueKind != JsonValueKind.Object)
            {
                Warn($"{file} has no settings for the radio's audio, so it was skipped.");
                return;
            }

            if (!Prop(radio, "device", out JsonElement dev) || Str(dev) is not string device)
            {
                Warn($"{file} has no selected output, so it was skipped.");
                return;
            }

            var deviceId = new SettingId(owner, "device");
            if (Target(deviceId, $"{file} device", out SettingDescriptor d))
            {
                if (d.Type == SettingType.Enum && d.Options.Any(o => o.Value == device))
                {
                    Add(deviceId, MainViewModel.JsonString(device), $"{file} device", ImportCategory.Audio, null);
                }
                else
                {
                    Warn($"{file}: the output \"{Show(device)}\" isn't one ZeeSDR can see now, so ZeeSDR keeps its own choice.");
                }
            }

            if (Prop(radio, "devices", out JsonElement devices) && Prop(devices, device, out JsonElement rate))
            {
                if (rate.ValueKind == JsonValueKind.Object && Prop(rate, "sampleRate", out JsonElement inner))
                {
                    rate = inner;
                }

                if (Whole(rate) is long r && r > 0)
                {
                    Choice(new SettingId(owner, "sampleRate"), Number(r), $"{file} sample rate", ImportCategory.Audio);
                }
                else
                {
                    Warn($"{file} sample rate isn't a whole number, so it was skipped.");
                }
            }
        }

        private void ReadBookmarks(JsonElement c)
        {
            const string file = BookmarksConfig;
            if (!Prop(c, "lists", out JsonElement lists) || lists.ValueKind != JsonValueKind.Object)
            {
                Warn($"{file} has no bookmark lists, so it was skipped.");
                return;
            }

            int total = 0, skipped = 0, badLists = 0;
            foreach (JsonProperty lp in lists.EnumerateObject())
            {
                if (total >= BookmarkStore.MaxShown)
                {
                    break;
                }

                if (bookmarks.Count >= MaxLists)
                {
                    Warn($"{file} has more than {MaxLists} lists; the rest were skipped.");
                    break;
                }

                JsonElement l = lp.Value;
                if (l.ValueKind != JsonValueKind.Object || !Prop(l, "bookmarks", out JsonElement items) || items.ValueKind != JsonValueKind.Object)
                {
                    badLists++;
                    continue;
                }

                string listName = Clip(NameOf(lp) ?? "");
                listName = listName.Length == 0 ? "Imported" : listName;
                bool shown = !Prop(l, "showOnWaterfall", out JsonElement show) || Bool(show) != false;
                var list = new List<Bookmark>();
                int n = 0;
                foreach (JsonProperty bp in items.EnumerateObject())
                {
                    n++;
                    if (total >= BookmarkStore.MaxShown)
                    {
                        Warn($"{file} has more than {BookmarkStore.MaxShown} bookmarks; only the first {BookmarkStore.MaxShown} were imported.");
                        break;
                    }

                    JsonElement b = bp.Value;
                    if (!Prop(b, "frequency", out JsonElement fe) || Num(fe) is not double hz || hz <= 0 || hz > SdrppMaps.MaxFrequencyHz)
                    {
                        skipped++;
                        continue;
                    }

                    double? bw = Prop(b, "bandwidth", out JsonElement be) && Num(be) is double w && w > 0 ? w : null;
                    string? mode = Prop(b, "mode", out JsonElement me) && Num(me) is double m ? SdrppMaps.DemodName(m) : null;
                    string name = Clip(NameOf(bp) ?? "");
                    list.Add(new Bookmark(name.Length == 0 ? $"Bookmark {n}" : name, hz, bw, mode, listName));
                    total++;
                }

                bookmarks.Add(new BookmarkList(listName, shown, list));
            }

            if (skipped > 0)
            {
                Warn($"{file}: {skipped} bookmark(s) had no usable frequency and were skipped.");
            }

            if (badLists > 0)
            {
                Warn($"{file}: {badLists} list(s) weren't bookmark lists and were skipped.");
            }
        }

        // ---- res ---------------------------------------------------------------------------------------------------

        private void ReadResources()
        {
            const string res = "res";
            if (Probe(res, warnLink: true) != Kind.Directory)
            {
                return;
            }

            string plans = Path.Combine(res, "bandplans");
            if (Probe(plans, warnLink: true) == Kind.Directory)
            {
                ReadBandPlans(plans);
            }

            bool builtIn = colorMap is not null && targets.PaletteNames.Any(n => n.Equals(colorMap, StringComparison.OrdinalIgnoreCase));
            string maps = Path.Combine(res, "colormaps");
            if (colorMap is not null && !builtIn && Probe(maps, warnLink: true) == Kind.Directory)
            {
                ReadColormap(maps);
            }
        }

        /// <summary>The <c>*.json</c> files of a folder inside <c>res</c> (sorted, at most <paramref name="max"/>); links are skipped with a warning.</summary>
        private List<string> ListJson(string relDir, int max, string what)
        {
            if (Open(relDir) is not { } dir)
            {
                return [];
            }

            if (!ContainedFile.IsPlainDirectory(rootFinal, dir, relDir))
            {
                Warn("skipped a link: " + Name(relDir));
                return [];
            }

            var found = new List<(string Name, FileAttributes Attributes)>();
            try
            {
                var options = new EnumerationOptions
                {
                    RecurseSubdirectories = false,
                    IgnoreInaccessible = true,
                    AttributesToSkip = 0,
                    MatchType = MatchType.Simple,
                    MatchCasing = MatchCasing.CaseInsensitive,
                };
                foreach (FileInfo f in new DirectoryInfo(dir).EnumerateFiles("*.json", options).Take(MaxListedFiles))
                {
                    found.Add((f.Name, f.Attributes));
                }
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or System.Security.SecurityException)
            {
                Warn($"{Name(relDir)} couldn't be read ({e.GetType().Name}).");
                return [];
            }

            found.Sort((a, b) => StringComparer.OrdinalIgnoreCase.Compare(a.Name, b.Name));
            if (found.Count > max)
            {
                Warn($"{Name(relDir)} has more than {max} {what}; only the first {max} were read.");
            }

            var result = new List<string>();
            foreach ((string name, FileAttributes attributes) in found.Take(max))
            {
                string rel = Path.Combine(relDir, name);
                if ((attributes & FileAttributes.ReparsePoint) != 0)
                {
                    Warn("skipped a link: " + Name(rel));
                }
                else
                {
                    result.Add(rel);
                }
            }

            return result;
        }

        private void ReadBandPlans(string relDir)
        {
            long budget = MaxBandPlanChars;
            foreach (string rel in ListJson(relDir, MaxBandPlanFiles, "band-plan files"))
            {
                if (Text(rel) is not { } text)
                {
                    continue;
                }

                budget -= text.Length;
                if (budget < 0)
                {
                    Warn($"{Name(relDir)} holds too much; the band plans from {Name(Path.GetFileName(rel))} on were skipped.");
                    return;
                }

                if (!BandPlanCatalog.TryNormalize(text, Name(rel), Warn, out BandPlan? plan, out string? json))
                {
                    continue;
                }

                if (targets.ShippedBandPlans.Any(n => n.Equals(plan!.Name, StringComparison.OrdinalIgnoreCase)))
                {
                    continue; // ZeeSDR ships its own copy of this plan
                }

                if (bandPlans.Any(p => p.Name.Equals(plan!.Name, StringComparison.OrdinalIgnoreCase)))
                {
                    Warn($"{Name(rel)}: another file already has a band plan called \"{Show(plan!.Name)}\", so it was skipped.");
                    continue;
                }

                bandPlans.Add((plan!.Name, json!));
            }
        }

        private void ReadColormap(string relDir)
        {
            foreach (string rel in ListJson(relDir, MaxColormapFiles, "colormap files"))
            {
                using JsonDocument? doc = Parse(rel);
                if (doc is null || !Prop(doc.RootElement, "name", out JsonElement n) || Str(n) is not string name ||
                    !name.Equals(colorMap, StringComparison.OrdinalIgnoreCase))
                {
                    continue;
                }

                if (name.Length > MaxPaletteNameLength || name.Trim().Length == 0)
                {
                    Warn($"{Name(rel)}: the colour scheme's name is too long or empty, so it was skipped.");
                    return;
                }

                palettes.Add((name, doc.RootElement.GetRawText()));
                paletteName = name;
                return;
            }
        }

        private void ResolveDisplay()
        {
            if (colorMap is not null && paletteName is null)
            {
                string? builtIn = targets.PaletteNames.FirstOrDefault(n => n.Equals(colorMap, StringComparison.OrdinalIgnoreCase));
                if (builtIn is not null)
                {
                    paletteName = builtIn;
                }
                else
                {
                    Warn($"config.json colorMap \"{Show(colorMap)}\" wasn't found in res\\colormaps, so the waterfall keeps its colours.");
                }
            }

            if (bandPlanWanted is { } wanted)
            {
                string? found = targets.ShippedBandPlans.FirstOrDefault(n => n.Equals(wanted, StringComparison.OrdinalIgnoreCase))
                    ?? bandPlans.Select(p => p.Name).FirstOrDefault(n => n.Equals(wanted, StringComparison.OrdinalIgnoreCase));
                if (found is null)
                {
                    Warn($"config.json bandPlan \"{Show(wanted)}\" isn't available, so it was skipped.");
                }

                bandPlanWanted = found;
            }
        }
    }
}
