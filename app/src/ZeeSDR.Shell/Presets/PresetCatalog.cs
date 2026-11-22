// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text.Json;
using System.Text.RegularExpressions;
using ZeeSDR.Shell.Import;

namespace ZeeSDR.Shell.Presets;

/// <summary>
/// The presets: the shipped ones (<c>&lt;exe&gt;\presets</c>) and the user's own (<c>%APPDATA%\ZeeSDR\presets</c>). Preset
/// files are untrusted: each is at most 64 KiB, at most 64 files are read per folder, JSON nests at most 16 levels, numbers
/// must be finite, links are skipped, and anything outside the strict <c>zeesdr-preset/1</c> schema refuses the whole file.
/// A refused file is logged and skipped; loading never throws for a folder's content.
/// </summary>
public sealed partial class PresetCatalog
{
    public const string SchemaId = "zeesdr-preset/1";

    /// <summary>The largest preset file, in bytes.</summary>
    public const int MaxFileBytes = 64 * 1024;

    /// <summary>The most preset files read from one folder.</summary>
    public const int MaxFiles = 64;

    /// <summary>The deepest JSON nesting a preset may use.</summary>
    public const int MaxDepth = 16;

    /// <summary>The longest label.</summary>
    public const int MaxLabel = 48;

    private const int MaxText = 1000;
    private const int MaxRanges = 16;
    private const int MaxRegions = 64;
    private const int MaxListed = 4096;
    private const double MaxHz = 1e12;

    private static readonly HashSet<string> AllowedKeys = new(StringComparer.Ordinal)
    {
        "schema", "id", "order", "label", "description", "rangesHz", "tuneHz", "mode", "bandwidthHz", "stepHz", "deemphasis", "rds", "squelch", "noiseReduction", "decoder", "note", "infoOnly", "wizard",
    };

    private static readonly HashSet<string> Modes = new(StringComparer.Ordinal) { "WFM", "NFM", "AM", "DSB", "USB", "LSB", "CW", "RAW" };

    private static readonly HashSet<string> Deemphases = new(StringComparer.Ordinal) { "none", "22us", "50us", "75us" };

    private static readonly HashSet<string> NoiseReductionLevels = new(StringComparer.Ordinal) { "off", "light", "medium", "strong" };

    private readonly Dictionary<string, Preset> byId;

    private PresetCatalog(IReadOnlyList<Preset> all)
    {
        All = all;
        byId = all.ToDictionary(p => p.Id, StringComparer.Ordinal);
    }

    /// <summary>Every preset, shipped first, then by <see cref="Preset.Order"/> and label. Ids are unique.</summary>
    public IReadOnlyList<Preset> All { get; }

    /// <summary>An empty catalog.</summary>
    public static PresetCatalog Empty { get; } = new([]);

    /// <summary>The preset with <paramref name="id"/>, or null.</summary>
    public Preset? Get(string id) => id is not null && byId.TryGetValue(id, out Preset? p) ? p : null;

    /// <summary><see cref="Load"/> on the thread pool (it does blocking file I/O).</summary>
    public static Task<PresetCatalog> LoadAsync(string shippedDir, string userDir, Action<string> log) =>
        Task.Run(() => Load(shippedDir, userDir, log));

    /// <summary>
    /// Reads both folders (blocking file I/O: call it off the UI thread, or use <see cref="LoadAsync"/>). A missing folder
    /// is empty. When an id appears in both, the shipped preset wins and the user file is logged.
    /// </summary>
    public static PresetCatalog Load(string shippedDir, string userDir, Action<string> log)
    {
        ArgumentNullException.ThrowIfNull(log);
        var found = new Dictionary<string, Preset>(StringComparer.Ordinal);
        foreach ((string? dir, bool shipped) in new[] { (shippedDir, true), (userDir, false) })
        {
            if (string.IsNullOrWhiteSpace(dir))
            {
                continue;
            }

            foreach ((string name, Preset p) in ReadFolder(dir, shipped, log))
            {
                if (found.TryGetValue(p.Id, out Preset? existing))
                {
                    log(existing.Shipped && !shipped
                        ? $"presets: {name} has the id '{p.Id}' of a shipped preset; the shipped one is used"
                        : $"presets: {name} repeats the id '{p.Id}'; the first one is used");
                    continue;
                }

                if (p.IgnoredDecoder is { } unknown)
                {
                    log($"presets: {name} offers the decoder '{unknown}', which ZeeSDR doesn't have; it is ignored");
                }

                found[p.Id] = p;
            }
        }

        List<Preset> all = [.. found.Values
            .OrderBy(p => p.Shipped ? 0 : 1)
            .ThenBy(p => p.Order)
            .ThenBy(p => p.Label, StringComparer.OrdinalIgnoreCase)
            .ThenBy(p => p.Id, StringComparer.Ordinal)];
        return new PresetCatalog(all);
    }

    /// <summary>Parses one preset file's text. Returns null and says why in <paramref name="problem"/> when it is refused.</summary>
    public static Preset? Parse(string json, bool shipped, out string? problem)
    {
        ArgumentNullException.ThrowIfNull(json);

        // The limit is in UTF-8 bytes, as for a file; a string is never fewer UTF-8 bytes than chars, so a long one is refused uncounted.
        if (json.Length > MaxFileBytes || System.Text.Encoding.UTF8.GetByteCount(json) > MaxFileBytes)
        {
            problem = $"larger than {MaxFileBytes} bytes";
            return null;
        }

        try
        {
            using JsonDocument doc = JsonDocument.Parse(json, new JsonDocumentOptions { MaxDepth = MaxDepth });
            return FromRoot(doc.RootElement, shipped, out problem);
        }
        catch (JsonException ex)
        {
            problem = "not valid JSON: " + Escape(ex.Message);
            return null;
        }
    }

    /// <summary>Parses one preset file's bytes (UTF-8, validated). Returns null with <paramref name="problem"/> when refused.</summary>
    internal static Preset? Parse(ReadOnlyMemory<byte> utf8, bool shipped, out string? problem)
    {
        if (utf8.Length > MaxFileBytes)
        {
            problem = $"larger than {MaxFileBytes} bytes";
            return null;
        }

        if (utf8.Length == 0)
        {
            problem = "the file is empty";
            return null;
        }

        if (!System.Text.Unicode.Utf8.IsValid(utf8.Span))
        {
            problem = "the file is not valid UTF-8 text";
            return null;
        }

        try
        {
            using JsonDocument doc = JsonDocument.Parse(utf8, new JsonDocumentOptions { MaxDepth = MaxDepth });
            return FromRoot(doc.RootElement, shipped, out problem);
        }
        catch (JsonException ex)
        {
            problem = "not valid JSON: " + Escape(ex.Message);
            return null;
        }
    }

    private static List<(string Name, Preset Preset)> ReadFolder(string dir, bool shipped, Action<string> log)
    {
        string[] files;
        string? rootFinal;
        try
        {
            if (!Directory.Exists(dir))
            {
                return [];
            }

            rootFinal = ContainedFile.DirectoryFinalPath(dir);
            files = [.. Directory.EnumerateFiles(dir, "*.json").Take(MaxListed).Order(StringComparer.OrdinalIgnoreCase)];
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException)
        {
            log($"presets: could not list {dir}: {e.Message}");
            return [];
        }

        if (rootFinal is null)
        {
            log($"presets: could not open {dir}");
            return [];
        }

        if (files.Length > MaxFiles)
        {
            log($"presets: {dir} has more than {MaxFiles} files; only the first {MaxFiles} are read");
            files = files[..MaxFiles];
        }

        var result = new List<(string, Preset)>();
        foreach (string full in files)
        {
            string name = Path.GetFileName(full);
            byte[]? bytes = ReadOne(rootFinal, full, name, log);
            if (bytes is null)
            {
                continue;
            }

            Preset? p = Parse(bytes, shipped, out string? problem);
            if (p is null)
            {
                log($"presets: skipped {name}: {problem}");
                continue;
            }

            result.Add((name, p));
        }

        return result;
    }

    private static byte[]? ReadOne(string rootFinal, string full, string name, Action<string> log)
    {
        try
        {
            if ((File.GetAttributes(full) & FileAttributes.ReparsePoint) != 0)
            {
                log($"presets: skipped a link: {name}");
                return null;
            }

            using FileStream? fs = ContainedFile.OpenRead(rootFinal, full, name);
            if (fs is null)
            {
                log($"presets: skipped {name}: it is a link or could not be opened");
                return null;
            }

            if (fs.Length > MaxFileBytes)
            {
                log($"presets: skipped {name}: larger than {MaxFileBytes} bytes");
                return null;
            }

            byte[] buf = new byte[MaxFileBytes + 1];
            int total = 0;
            int n;
            while (total < buf.Length && (n = fs.Read(buf, total, buf.Length - total)) > 0)
            {
                total += n;
            }

            if (total > MaxFileBytes)
            {
                log($"presets: skipped {name}: larger than {MaxFileBytes} bytes");
                return null;
            }

            int skip = total >= 3 && buf[0] == 0xEF && buf[1] == 0xBB && buf[2] == 0xBF ? 3 : 0;
            return buf.AsSpan(skip, total - skip).ToArray();
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            log($"presets: skipped {name}: {e.Message}");
            return null;
        }
    }

    private static Preset? FromRoot(JsonElement root, bool shipped, out string? problem)
    {
        try
        {
            problem = null;
            return Build(root, shipped);
        }
        catch (PresetFormatException ex)
        {
            problem = ex.Message;
            return null;
        }
    }

    private static Preset Build(JsonElement root, bool shipped)
    {
        if (root.ValueKind != JsonValueKind.Object)
        {
            throw new PresetFormatException("the file is not a JSON object");
        }

        var props = new Dictionary<string, JsonElement>(StringComparer.Ordinal);
        foreach (JsonProperty p in root.EnumerateObject())
        {
            if (!AllowedKeys.Contains(p.Name))
            {
                throw new PresetFormatException($"unknown field '{Clip(p.Name)}'");
            }

            if (!props.TryAdd(p.Name, p.Value))
            {
                throw new PresetFormatException($"the field '{p.Name}' appears twice");
            }
        }

        string schema = RequiredString(props, "schema");
        if (!string.Equals(schema, SchemaId, StringComparison.Ordinal))
        {
            throw new PresetFormatException($"schema is '{Clip(schema)}', not '{SchemaId}'");
        }

        string id = RequiredString(props, "id");
        if (!IdPattern().IsMatch(id))
        {
            throw new PresetFormatException($"id '{Clip(id)}' must be 1-64 of a-z, 0-9 and '-'");
        }

        if (id == PresetItem.CustomId)
        {
            throw new PresetFormatException("the id 'custom' is reserved for the built-in Custom choice");
        }

        int order = 1000;
        if (props.TryGetValue("order", out JsonElement o))
        {
            double d = Number(o, "order");
            if (d != Math.Floor(d) || d < -1e6 || d > 1e6)
            {
                throw new PresetFormatException("order must be a whole number between -1000000 and 1000000");
            }

            order = (int)d;
        }

        string label = RequiredString(props, "label");
        if (label.Length > MaxLabel)
        {
            throw new PresetFormatException($"label is longer than {MaxLabel} characters");
        }

        string description = RequiredString(props, "description");
        if (description.Length > MaxText)
        {
            throw new PresetFormatException($"description is longer than {MaxText} characters");
        }

        string? note = null;
        if (props.TryGetValue("note", out JsonElement n))
        {
            note = String(n, "note");
            if (note.Length > MaxText)
            {
                throw new PresetFormatException($"note is longer than {MaxText} characters");
            }
        }

        bool infoOnly = false;
        if (props.TryGetValue("infoOnly", out JsonElement io))
        {
            infoOnly = io.ValueKind switch
            {
                JsonValueKind.True => true,
                JsonValueKind.False => false,
                _ => throw new PresetFormatException("infoOnly must be true or false"),
            };
        }

        bool inWizard = true;
        if (props.TryGetValue("wizard", out JsonElement wz))
        {
            inWizard = wz.ValueKind switch
            {
                JsonValueKind.True => true,
                JsonValueKind.False => false,
                _ => throw new PresetFormatException("wizard must be true or false"),
            };
        }

        if (!props.TryGetValue("rangesHz", out JsonElement rangesEl))
        {
            throw new PresetFormatException("rangesHz is missing");
        }

        Regional<IReadOnlyList<HzRange>> ranges = ReadRegional(rangesEl, "rangesHz", ReadRanges);

        if (infoOnly)
        {
            foreach (string k in new[] { "tuneHz", "mode", "bandwidthHz", "stepHz", "deemphasis", "rds", "squelch", "noiseReduction" })
            {
                if (props.ContainsKey(k))
                {
                    throw new PresetFormatException($"an infoOnly preset can't set {k}");
                }
            }
        }

        Regional<double>? tune = props.TryGetValue("tuneHz", out JsonElement t)
            ? ReadRegional(t, "tuneHz", (e, w) => Hz(e, w))
            : null;

        string? mode = null;
        if (props.TryGetValue("mode", out JsonElement m))
        {
            mode = String(m, "mode");
            if (!Modes.Contains(mode))
            {
                throw new PresetFormatException($"mode '{Clip(mode)}' must be one of {string.Join(" ", Modes)}");
            }
        }

        double? bandwidth = null;
        if (props.TryGetValue("bandwidthHz", out JsonElement b))
        {
            double bw = Number(b, "bandwidthHz");
            if (bw < 50 || bw > 250_000)
            {
                throw new PresetFormatException("bandwidthHz must be between 50 and 250000");
            }

            bandwidth = bw;
        }

        Regional<int>? step = props.TryGetValue("stepHz", out JsonElement s)
            ? ReadRegional(s, "stepHz", (e, w) =>
            {
                double v = Number(e, w);
                if (v != Math.Floor(v) || v < 1 || v > 1e9)
                {
                    throw new PresetFormatException($"{w} must be a whole number between 1 and 1000000000");
                }

                return (int)v;
            })
            : null;

        Regional<string>? deemphasis = props.TryGetValue("deemphasis", out JsonElement de)
            ? ReadRegional(de, "deemphasis", (e, w) =>
            {
                string v = String(e, w);
                if (!Deemphases.Contains(v))
                {
                    throw new PresetFormatException($"{w} '{Clip(v)}' must be one of none 22us 50us 75us");
                }

                return v;
            })
            : null;

        bool? rds = null;
        if (props.TryGetValue("rds", out JsonElement rd))
        {
            rds = rd.ValueKind switch
            {
                JsonValueKind.True => true,
                JsonValueKind.False => false,
                _ => throw new PresetFormatException("rds must be true or false"),
            };
        }

        bool? squelch = null;
        if (props.TryGetValue("squelch", out JsonElement sq))
        {
            squelch = sq.ValueKind switch
            {
                JsonValueKind.True => true,
                JsonValueKind.False => false,
                _ => throw new PresetFormatException("squelch must be true or false"),
            };
        }

        string? noiseReduction = null;
        if (props.TryGetValue("noiseReduction", out JsonElement nr))
        {
            noiseReduction = nr.ValueKind == JsonValueKind.String && nr.GetString() is { } level && NoiseReductionLevels.Contains(level)
                ? level
                : throw new PresetFormatException("noiseReduction must be \"off\", \"light\", \"medium\" or \"strong\"");
        }

        if (tune is not null)
        {
            // Every region either field names, plus the default (an empty region), must tune inside its own ranges (R30).
            IEnumerable<string> regions = tune.Regions.Keys.Prepend("").Concat(ranges.Regions.Keys).Distinct(StringComparer.Ordinal);
            foreach (string r in regions)
            {
                double hz = tune.For(r);
                if (!ranges.For(r).Any(x => x.Contains(hz)))
                {
                    string where = r.Length == 0 ? "" : $" for region {r}";
                    throw new PresetFormatException($"tuneHz {hz.ToString(CultureInfo.InvariantCulture)}{where} is outside its rangesHz");
                }
            }
        }

        string? decoder = null;
        string? ignored = null;
        if (props.TryGetValue("decoder", out JsonElement dec))
        {
            if (dec.ValueKind != JsonValueKind.String || dec.GetString() is not { Length: > 0 and <= 64 } module)
            {
                throw new PresetFormatException("decoder must be a module name");
            }

            if (ZeeSDR.Shell.Decoders.DecoderCatalog.ByModule(module) is null)
            {
                ignored = Escape(module); // unknown: ignored, and logged by Load
            }
            else
            {
                decoder = module;
            }
        }

        return new Preset(id, order, label, description, ranges, tune, mode, bandwidth, step, deemphasis, note, infoOnly, shipped)
        {
            Rds = rds,
            Squelch = squelch,
            NoiseReduction = noiseReduction,
            Decoder = decoder,
            IgnoredDecoder = ignored,
            InWizard = inWizard,
        };
    }

    private static Regional<T> ReadRegional<T>(JsonElement e, string what, Func<JsonElement, string, T> read)
    {
        if (e.ValueKind != JsonValueKind.Object)
        {
            return new Regional<T>(read(e, what));
        }

        T? def = default;
        bool hasDefault = false;
        bool hasRegions = false;
        var regions = new Dictionary<string, T>(StringComparer.Ordinal);
        foreach (JsonProperty p in e.EnumerateObject())
        {
            switch (p.Name)
            {
                case "default" when !hasDefault:
                    def = read(p.Value, what);
                    hasDefault = true;
                    break;
                case "regions" when !hasRegions:
                    hasRegions = true;
                    if (p.Value.ValueKind != JsonValueKind.Object)
                    {
                        throw new PresetFormatException($"{what}.regions must be an object");
                    }

                    foreach (JsonProperty r in p.Value.EnumerateObject())
                    {
                        if (!RegionPattern().IsMatch(r.Name))
                        {
                            throw new PresetFormatException($"{what}: region '{Clip(r.Name)}' must be two upper-case letters");
                        }

                        if (regions.Count >= MaxRegions)
                        {
                            throw new PresetFormatException($"{what} has more than {MaxRegions} regions");
                        }

                        if (!regions.TryAdd(r.Name, read(r.Value, $"{what}.regions.{r.Name}")))
                        {
                            throw new PresetFormatException($"{what}: region {r.Name} appears twice");
                        }
                    }

                    break;
                default:
                    throw new PresetFormatException($"{what}: unknown or repeated field '{Clip(p.Name)}'");
            }
        }

        if (!hasDefault)
        {
            throw new PresetFormatException($"{what} needs a default");
        }

        return new Regional<T>(def!, regions);
    }

    private static IReadOnlyList<HzRange> ReadRanges(JsonElement e, string what)
    {
        if (e.ValueKind != JsonValueKind.Array)
        {
            throw new PresetFormatException($"{what} must be a list of [low, high] pairs");
        }

        var list = new List<HzRange>();
        foreach (JsonElement pair in e.EnumerateArray())
        {
            if (pair.ValueKind != JsonValueKind.Array || pair.GetArrayLength() != 2)
            {
                throw new PresetFormatException($"{what}: each range must be [low, high]");
            }

            double low = Hz(pair[0], what);
            double high = Hz(pair[1], what);
            if (!(low < high))
            {
                throw new PresetFormatException($"{what}: a range's low end must be below its high end");
            }

            if (list.Count >= MaxRanges)
            {
                throw new PresetFormatException($"{what} has more than {MaxRanges} ranges");
            }

            list.Add(new HzRange(low, high));
        }

        if (list.Count == 0)
        {
            throw new PresetFormatException($"{what} is empty");
        }

        return list;
    }

    private static double Hz(JsonElement e, string what)
    {
        double v = Number(e, what);
        if (v < 0 || v > MaxHz)
        {
            throw new PresetFormatException($"{what} must be between 0 and 1e12 Hz");
        }

        return v;
    }

    private static double Number(JsonElement e, string what)
    {
        if (e.ValueKind != JsonValueKind.Number || !e.TryGetDouble(out double v) || !double.IsFinite(v))
        {
            throw new PresetFormatException($"{what} must be a finite number");
        }

        return v;
    }

    private static string String(JsonElement e, string what) =>
        e.ValueKind == JsonValueKind.String ? e.GetString()! : throw new PresetFormatException($"{what} must be a string");

    private static string RequiredString(Dictionary<string, JsonElement> props, string key)
    {
        if (!props.TryGetValue(key, out JsonElement e))
        {
            throw new PresetFormatException($"{key} is missing");
        }

        string s = String(e, key);
        if (string.IsNullOrWhiteSpace(s))
        {
            throw new PresetFormatException($"{key} is empty");
        }

        return s;
    }

    /// <summary>
    /// File text quoted in a problem (which is logged): at most 64 characters, with control and format characters (new
    /// lines, ESC, bidi overrides, line separators) written as <c>\uXXXX</c>, so a preset can't forge or reorder log lines.
    /// </summary>
    internal static string Clip(string s) => s.Length <= 64 ? Escape(s) : Escape(s[..64]) + "…";

    /// <summary><paramref name="s"/> with control and format characters written as <c>\uXXXX</c>.</summary>
    private static string Escape(string s)
    {
        var sb = new System.Text.StringBuilder(s.Length + 8);
        foreach (char c in s)
        {
            if (char.IsControl(c) || char.IsSurrogate(c) ||
                CharUnicodeInfo.GetUnicodeCategory(c) is UnicodeCategory.Format or UnicodeCategory.LineSeparator or UnicodeCategory.ParagraphSeparator)
            {
                sb.Append("\\u").Append(((int)c).ToString("X4", CultureInfo.InvariantCulture));
            }
            else
            {
                sb.Append(c);
            }
        }

        return sb.ToString();
    }

    [GeneratedRegex(@"^[a-z0-9-]{1,64}\z", RegexOptions.CultureInvariant)]
    private static partial Regex IdPattern();

    [GeneratedRegex(@"^[A-Z]{2}\z", RegexOptions.CultureInvariant)]
    private static partial Regex RegionPattern();

    /// <summary>A schema violation; its message is the problem reported for the file.</summary>
    private sealed class PresetFormatException(string message) : Exception(message);
}
