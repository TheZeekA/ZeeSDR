// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text;
using System.Text.Json;

namespace ZeeSDR.Shell.Settings;

/// <summary>A parsed <c>zse_get_schema</c> result. <see cref="Problems"/> lists everything that was skipped or defaulted.</summary>
public sealed record ParsedSchema(
    string Owner,
    IReadOnlyList<SettingDescriptor> Settings,
    IReadOnlyDictionary<string, JsonElement> Values,
    IReadOnlyList<string> Problems)
{
    public ParsedSchema(string owner, IReadOnlyList<SettingDescriptor> settings, IReadOnlyDictionary<string, JsonElement> values)
        : this(owner, settings, values, [])
    {
    }
}

/// <summary>
/// Turns the engine's schema JSON into descriptors. The JSON is untrusted: <see cref="Parse"/> never throws on
/// content, takes at most 4 MiB, nests at most 64 levels and accepts finite numbers only. Whatever can't be read
/// is skipped or defaulted and reported in <see cref="ParsedSchema.Problems"/>.
/// </summary>
public static class SchemaParser
{
    /// <summary>The largest accepted input, in bytes.</summary>
    public const int MaxBytes = 4 * 1024 * 1024;

    /// <summary>The deepest accepted JSON nesting.</summary>
    public const int MaxDepth = 64;

    /// <summary>The most settings read from one owner.</summary>
    public const int MaxSettings = 4096;

    private const int MaxProblems = 50;

    private static readonly Dictionary<string, SettingType> Types = new(StringComparer.Ordinal)
    {
        ["bool"] = SettingType.Bool,
        ["int"] = SettingType.Int,
        ["float"] = SettingType.Float,
        ["enum"] = SettingType.Enum,
        ["frequency"] = SettingType.Frequency,
        ["string"] = SettingType.String,
        ["file"] = SettingType.File,
        ["folder"] = SettingType.Folder, // ABI 3: an absolute folder path (the Recorder's folder)
        ["action"] = SettingType.Action,
        ["color"] = SettingType.Color,
    };

    public static ParsedSchema Parse(string json)
    {
        var problems = new Problems();
        if (json is null)
        {
            problems.Add("schema is missing");
            return Failed(problems);
        }

        // Cheap length test first: a string over MaxBytes chars can't fit, and GetByteCount would scan it all.
        if (json.Length > MaxBytes || Encoding.UTF8.GetByteCount(json) > MaxBytes)
        {
            problems.Add("schema is larger than 4 MiB");
            return Failed(problems);
        }

        JsonDocument doc;
        try
        {
            doc = JsonDocument.Parse(json, new JsonDocumentOptions { MaxDepth = MaxDepth });
        }
        catch (JsonException ex)
        {
            problems.Add("schema is not valid JSON: " + ex.Message);
            return Failed(problems);
        }

        using (doc)
        {
            return ParseRoot(doc.RootElement, problems);
        }
    }

    private static ParsedSchema Failed(Problems problems) =>
        new("", [], new Dictionary<string, JsonElement>(), problems.List);

    private static ParsedSchema ParseRoot(JsonElement root, Problems problems)
    {
        if (root.ValueKind != JsonValueKind.Object)
        {
            problems.Add("schema is not an object");
            return Failed(problems);
        }

        string owner = Str(root, "owner", "schema", problems);
        if (owner.Length == 0)
        {
            problems.Add("schema has no owner");
        }

        var settings = new List<SettingDescriptor>();
        var values = new Dictionary<string, JsonElement>(StringComparer.Ordinal);
        if (!root.TryGetProperty("settings", out JsonElement arr) || arr.ValueKind != JsonValueKind.Array)
        {
            problems.Add("'settings' is missing or not an array");
            return new ParsedSchema(owner, settings, values, problems.List);
        }

        var seen = new HashSet<string>(StringComparer.Ordinal);
        int index = -1;
        foreach (JsonElement s in arr.EnumerateArray())
        {
            index++;
            if (settings.Count >= MaxSettings)
            {
                problems.Add($"more than {MaxSettings} settings; the rest are ignored");
                break;
            }

            if (s.ValueKind != JsonValueKind.Object)
            {
                problems.Add($"setting #{index} is not an object");
                continue;
            }

            if (!s.TryGetProperty("key", out JsonElement keyEl) || keyEl.ValueKind != JsonValueKind.String || keyEl.GetString() is not { Length: > 0 } key)
            {
                problems.Add($"setting #{index} has no string key");
                continue;
            }

            if (!seen.Add(key))
            {
                problems.Add($"duplicate key '{key}'");
                continue;
            }

            string where = $"'{owner}'/'{key}'";
            SettingDescriptor d = ParseSetting(owner, key, s, where, problems);
            settings.Add(d);
            if (s.TryGetProperty("value", out JsonElement v) && v.ValueKind != JsonValueKind.Null && v.ValueKind != JsonValueKind.Undefined)
            {
                values[key] = v.Clone();
            }
        }

        return new ParsedSchema(owner, settings, values, problems.List);
    }

    private static SettingDescriptor ParseSetting(string owner, string key, JsonElement s, string where, Problems problems)
    {
        string rawType = Str(s, "type", where, problems);
        SettingType type = Types.TryGetValue(rawType, out SettingType t) ? t : SettingType.Unknown;
        if (type == SettingType.Unknown && rawType.Length > 0)
        {
            problems.Add($"{where}: unknown type '{rawType}'");
        }

        Tier tier = Tier.Simple;
        if (s.TryGetProperty("tier", out JsonElement tierEl))
        {
            string tierName = tierEl.ValueKind == JsonValueKind.String ? tierEl.GetString()! : "";
            if (tierName == "advanced")
            {
                tier = Tier.Advanced;
            }
            else if (tierName != "simple")
            {
                problems.Add($"{where}: unknown tier");
            }
        }

        JsonElement def = default;
        if (s.TryGetProperty("default", out JsonElement defEl))
        {
            def = defEl.Clone();
        }

        return new SettingDescriptor(
            new SettingId(owner, key),
            Str(s, "group", where, problems),
            Str(s, "label", where, problems),
            Str(s, "unit", where, problems),
            type,
            rawType,
            Num(s, "min", where, problems),
            Num(s, "max", where, problems),
            Num(s, "step", where, problems),
            ParseOptions(s, where, problems),
            def,
            tier,
            Str(s, "visibleWhen", where, problems),
            ParseHelp(s, where, problems),
            StrList(s, "related", where, problems),
            Bool(s, "visible", true, where, problems),
            Bool(s, "readOnly", false, where, problems),
            StrList(s, "fileExtensions", where, problems));
    }

    private static List<SettingOption> ParseOptions(JsonElement s, string where, Problems problems)
    {
        var list = new List<SettingOption>();
        if (!s.TryGetProperty("options", out JsonElement arr))
        {
            return list;
        }

        if (arr.ValueKind != JsonValueKind.Array)
        {
            problems.Add($"{where}: 'options' is not an array");
            return list;
        }

        foreach (JsonElement o in arr.EnumerateArray())
        {
            if (o.ValueKind != JsonValueKind.Object)
            {
                problems.Add($"{where}: an option is not an object");
                continue;
            }

            list.Add(new SettingOption(Str(o, "value", where, problems), Str(o, "label", where, problems), Str(o, "help", where, problems)));
        }

        return list;
    }

    private static SettingHelp ParseHelp(JsonElement s, string where, Problems problems)
    {
        if (!s.TryGetProperty("help", out JsonElement h))
        {
            return SettingHelp.Empty;
        }

        if (h.ValueKind != JsonValueKind.Object)
        {
            problems.Add($"{where}: 'help' is not an object");
            return SettingHelp.Empty;
        }

        return new SettingHelp(
            Str(h, "short", where, problems),
            Str(h, "detail", where, problems),
            Str(h, "effect", where, problems),
            Str(h, "whenToChange", where, problems));
    }

    private static string Str(JsonElement o, string name, string where, Problems problems)
    {
        if (!o.TryGetProperty(name, out JsonElement e) || e.ValueKind == JsonValueKind.Null)
        {
            return "";
        }

        if (e.ValueKind != JsonValueKind.String)
        {
            problems.Add($"{where}: '{name}' is not a string");
            return "";
        }

        return e.GetString() ?? "";
    }

    private static double Num(JsonElement o, string name, string where, Problems problems)
    {
        if (!o.TryGetProperty(name, out JsonElement e) || e.ValueKind == JsonValueKind.Null)
        {
            return 0;
        }

        if (e.ValueKind != JsonValueKind.Number || !e.TryGetDouble(out double v) || !double.IsFinite(v))
        {
            problems.Add($"{where}: '{name}' is not a finite number");
            return 0;
        }

        return v;
    }

    private static bool Bool(JsonElement o, string name, bool fallback, string where, Problems problems)
    {
        if (!o.TryGetProperty(name, out JsonElement e) || e.ValueKind == JsonValueKind.Null)
        {
            return fallback;
        }

        if (e.ValueKind is JsonValueKind.True or JsonValueKind.False)
        {
            return e.GetBoolean();
        }

        problems.Add($"{where}: '{name}' is not a boolean");
        return fallback;
    }

    private static List<string> StrList(JsonElement o, string name, string where, Problems problems)
    {
        var list = new List<string>();
        if (!o.TryGetProperty(name, out JsonElement e) || e.ValueKind == JsonValueKind.Null)
        {
            return list;
        }

        if (e.ValueKind != JsonValueKind.Array)
        {
            problems.Add($"{where}: '{name}' is not an array");
            return list;
        }

        foreach (JsonElement item in e.EnumerateArray())
        {
            if (item.ValueKind == JsonValueKind.String)
            {
                list.Add(item.GetString()!);
            }
            else
            {
                problems.Add($"{where}: an entry of '{name}' is not a string");
            }
        }

        return list;
    }

    /// <summary>Collects problem messages, capped so hostile input can't build an unbounded list.</summary>
    private sealed class Problems
    {
        private readonly List<string> list = [];

        public IReadOnlyList<string> List => list;

        public void Add(string message)
        {
            if (list.Count < MaxProblems)
            {
                list.Add(message);
            }
            else if (list.Count == MaxProblems)
            {
                list.Add("more problems were found and not listed");
            }
        }
    }
}
