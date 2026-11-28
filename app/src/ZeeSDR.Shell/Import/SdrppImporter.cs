// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text.Json;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Bookmarks;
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
    public static string NotSdrppWarning => ShellText.Get(HelpKeys.SdrppWarnNotSdrpp);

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

                Warn(ShellText.Fill(HelpKeys.SdrppWarn01, ("error", F(e.GetType().Name))));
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

        private static string F(object? v) => Convert.ToString(v, System.Globalization.CultureInfo.InvariantCulture) ?? "";

        private void Warn(string message)
        {
            if (warnings.Count < MaxWarnings && warned.Add(message))
            {
                warnings.Add(message);
                if (warnings.Count == MaxWarnings)
                {
                    warnings.Add(ShellText.Get(HelpKeys.SdrppWarnMore));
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
                        Warn(ShellText.Fill(HelpKeys.SdrppWarnLink, ("name", Name(rel))));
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
                Warn(ShellText.Fill(HelpKeys.SdrppWarn02, ("name", F(Name(rel))), ("error", F(e.GetType().Name))));
                return Kind.Missing;
            }
        }

        /// <summary>The full path of <paramref name="rel"/>, recorded in <see cref="ImportPlan.ReadPaths"/>; null (and a warning) if it would leave the folder.</summary>
        private string? Open(string rel)
        {
            string full = Path.GetFullPath(Path.Combine(root, rel));
            if (!ContainedFile.IsInside(root, full))
            {
                Warn(ShellText.Fill(HelpKeys.SdrppWarn03, ("name", F(Show(rel)))));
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
                Warn(ShellText.Fill(HelpKeys.SdrppWarn04, ("name", F(Name(rel)))));
                return;
            }

            using JsonDocument? doc = Parse(rel);
            if (doc is null)
            {
                return;
            }

            if (doc.RootElement.ValueKind != JsonValueKind.Object)
            {
                Warn(ShellText.Fill(HelpKeys.SdrppWarn05, ("name", F(Name(rel)))));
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
                Warn(ShellText.Fill(HelpKeys.SdrppWarn06, ("name", F(Name(rel))), ("error", F(e.GetType().Name))));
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
                Warn(ShellText.Fill(HelpKeys.SdrppWarn07, ("name", F(Name(rel)))));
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
                    Warn(ShellText.Fill(HelpKeys.SdrppWarnLink, ("name", Name(rel))));
                    return null;
                }

                return AtomicFile.ReadAllTextBounded(fs, Name(Path.GetFileName(rel)));
            }
            catch (InvalidDataException)
            {
                Warn(ShellText.Fill(HelpKeys.SdrppWarn08, ("name", F(Name(rel)))));
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or NotSupportedException or ArgumentException)
            {
                Warn(ShellText.Fill(HelpKeys.SdrppWarn02, ("name", F(Name(rel))), ("error", F(e.GetType().Name))));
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

            Warn(ShellText.Fill(HelpKeys.SdrppWarn09, ("from", F(from))));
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
                        Warn(ShellText.Fill(HelpKeys.SdrppWarn10, ("from", F(from))));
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
                        Warn(ShellText.Fill(HelpKeys.SdrppWarn11, ("from", F(from))));
                    }

                    break;
                default:
                    if (Str(v) is string s)
                    {
                        Choice(id, d, s, from, category, demod);
                    }
                    else
                    {
                        Warn(ShellText.Fill(HelpKeys.SdrppWarn12, ("from", F(from))));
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
                Warn(ShellText.Fill(HelpKeys.SdrppWarn13, ("from", F(from)), ("name", F(Show(value)))));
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
                    Warn(ShellText.Get(HelpKeys.SdrppWarn14));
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
                    Warn(ShellText.Get(HelpKeys.SdrppWarn15));
                }
            }

            if (Prop(c, "fftRate", out JsonElement rate))
            {
                var id = new SettingId(core, "fft.rate");
                if (Num(rate) is not double r)
                {
                    Warn(ShellText.Get(HelpKeys.SdrppWarn16));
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
                    Warn(ShellText.Get(HelpKeys.SdrppWarn17));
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
                    Warn(ShellText.Get(HelpKeys.SdrppWarn18));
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
                    Warn(ShellText.Fill(HelpKeys.SdrppWarnSource, ("name", Show(Str(src) ?? "?"))));
                }
            }

            if (Prop(c, "colorMap", out JsonElement map))
            {
                colorMap = Str(map);
                if (colorMap is null)
                {
                    Warn(ShellText.Get(HelpKeys.SdrppWarn19));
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
                    Warn(ShellText.Get(HelpKeys.SdrppWarn20));
                }
            }

            if (Prop(c, "bandPlan", out JsonElement plan))
            {
                bandPlanWanted = Str(plan);
                if (bandPlanWanted is null)
                {
                    Warn(ShellText.Get(HelpKeys.SdrppWarn21));
                }
            }

            if (Prop(c, "bandPlanEnabled", out JsonElement strip))
            {
                bandStrip = Bool(strip);
                if (bandStrip is null)
                {
                    Warn(ShellText.Get(HelpKeys.SdrppWarn22));
                }
            }
        }

        private void ReadRadio(JsonElement c)
        {
            if (!Prop(c, SdrppMaps.RadioOwner, out JsonElement radio) || radio.ValueKind != JsonValueKind.Object)
            {
                Warn(ShellText.Get(HelpKeys.SdrppWarn23));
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
                    Warn(ShellText.Get(HelpKeys.SdrppWarn24));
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
                    Warn(ShellText.Fill(HelpKeys.SdrppWarn25, ("demod", F(demod))));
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
                        Warn(ShellText.Fill(HelpKeys.SdrppWarn26, ("from", F(from))));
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
                Warn(ShellText.Fill(HelpKeys.SdrppWarn27, ("file", F(file))));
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
                    Warn(ShellText.Fill(HelpKeys.SdrppWarn28, ("file", F(file)), ("name", F(Show(device)))));
                }
            }

            if (!Prop(c, "devices", out JsonElement devices) || !Prop(devices, device, out JsonElement s) || s.ValueKind != JsonValueKind.Object)
            {
                Warn(ShellText.Fill(HelpKeys.SdrppWarn29, ("file", F(file))));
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
                    Warn(ShellText.Fill(HelpKeys.SdrppWarn30, ("file", F(file))));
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
                    Warn(ShellText.Fill(HelpKeys.SdrppWarn31, ("file", F(file))));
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
                    Warn(ShellText.Fill(HelpKeys.SdrppWarn32, ("file", F(file))));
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

                Warn(ShellText.Fill(HelpKeys.SdrppWarn33, ("file", F(file))));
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
                    Warn(ShellText.Fill(HelpKeys.SdrppWarn34, ("file", F(file))));
                }
            }
        }

        private void ReadAudio(JsonElement c)
        {
            const string file = AudioConfig;
            const string owner = SdrppMaps.AudioOwner;
            if (!Prop(c, "Radio", out JsonElement radio) || radio.ValueKind != JsonValueKind.Object)
            {
                Warn(ShellText.Fill(HelpKeys.SdrppWarn35, ("file", F(file))));
                return;
            }

            if (!Prop(radio, "device", out JsonElement dev) || Str(dev) is not string device)
            {
                Warn(ShellText.Fill(HelpKeys.SdrppWarn36, ("file", F(file))));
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
                    Warn(ShellText.Fill(HelpKeys.SdrppWarn37, ("file", F(file)), ("name", F(Show(device)))));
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
                    Warn(ShellText.Fill(HelpKeys.SdrppWarn38, ("file", F(file))));
                }
            }
        }

        private void ReadBookmarks(JsonElement c)
        {
            const string file = BookmarksConfig;
            if (SdrppFrequencyManagerFormat.Parse(c, "Imported", BookmarkStore.MaxShown) is not { } b)
            {
                Warn(ShellText.Fill(HelpKeys.SdrppWarn39, ("file", F(file))));
                return;
            }

            bookmarks.AddRange(b.Build().Lists);
            if (b.ListsCapped)
            {
                Warn(ShellText.Fill(HelpKeys.SdrppWarn40, ("file", F(file)), ("MaxLists", F(MaxLists))));
            }

            if (b.Capped)
            {
                Warn(ShellText.Fill(HelpKeys.SdrppWarn41, ("file", F(file)), ("v1", F(BookmarkStore.MaxShown))));
            }

            if (b.Skipped > 0)
            {
                Warn(ShellText.Fill(HelpKeys.SdrppWarn42, ("file", F(file)), ("v1", F(b.Skipped))));
            }

            if (b.BadLists > 0)
            {
                Warn(ShellText.Fill(HelpKeys.SdrppWarn43, ("file", F(file)), ("v1", F(b.BadLists))));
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
                Warn(ShellText.Fill(HelpKeys.SdrppWarnLink, ("name", Name(relDir))));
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
                Warn(ShellText.Fill(HelpKeys.SdrppWarn02, ("name", F(Name(relDir))), ("error", F(e.GetType().Name))));
                return [];
            }

            found.Sort((a, b) => StringComparer.OrdinalIgnoreCase.Compare(a.Name, b.Name));
            if (found.Count > max)
            {
                Warn(ShellText.Fill(HelpKeys.SdrppWarn44, ("name", F(Name(relDir))), ("max", F(max)), ("what", F(what))));
            }

            var result = new List<string>();
            foreach ((string name, FileAttributes attributes) in found.Take(max))
            {
                string rel = Path.Combine(relDir, name);
                if ((attributes & FileAttributes.ReparsePoint) != 0)
                {
                    Warn(ShellText.Fill(HelpKeys.SdrppWarnLink, ("name", Name(rel))));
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
                    Warn(ShellText.Fill(HelpKeys.SdrppWarn45, ("name", F(Name(relDir))), ("name1", F(Name(Path.GetFileName(rel))))));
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
                    Warn(ShellText.Fill(HelpKeys.SdrppWarn46, ("name", F(Name(rel))), ("name1", F(Show(plan!.Name)))));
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
                    Warn(ShellText.Fill(HelpKeys.SdrppWarn47, ("name", F(Name(rel)))));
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
                    Warn(ShellText.Fill(HelpKeys.SdrppWarn48, ("name", F(Show(colorMap)))));
                }
            }

            if (bandPlanWanted is { } wanted)
            {
                string? found = targets.ShippedBandPlans.FirstOrDefault(n => n.Equals(wanted, StringComparison.OrdinalIgnoreCase))
                    ?? bandPlans.Select(p => p.Name).FirstOrDefault(n => n.Equals(wanted, StringComparison.OrdinalIgnoreCase));
                if (found is null)
                {
                    Warn(ShellText.Fill(HelpKeys.SdrppWarn49, ("name", F(Show(wanted)))));
                }

                bandPlanWanted = found;
            }
        }
    }
}
