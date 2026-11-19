// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using System.Text.Json.Serialization;
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.Shell.Help;

/// <summary>A tip's title and text.</summary>
public sealed record TipText(string Title, string Text);

/// <summary>A value meaning: it applies when the value is below <see cref="Below"/> (JSON <c>null</c> is +∞, the last entry).</summary>
public sealed record ValueHint(double Below, string Text);

/// <summary>The help pack is missing a part or doesn't follow the <c>zeesdr-help/1</c> schema.</summary>
public sealed class HelpPackException : Exception
{
    public HelpPackException()
    {
    }

    public HelpPackException(string message)
        : base(message)
    {
    }

    public HelpPackException(string message, Exception innerException)
        : base(message, innerException)
    {
    }
}

/// <summary>
/// The shell's own copy (toolbar help, tips, coaching, wizard, driver page, value meanings and preset UI), from the
/// bundled <c>help.en-US.json</c> (plan P2). Setting help comes from descriptors; the pack's <c>settings</c> map can
/// override it per field (the Phase 5 localisation hook, empty in 1d).
/// </summary>
public sealed class HelpPack
{
    public const string SchemaId = "zeesdr-help/1";

    /// <summary>The deepest JSON nesting the pack may use.</summary>
    public const int MaxDepth = 16;

    private const string ResourceName = "ZeeSDR.Help.en-US.json";
    private const string SourceWildcard = "source.*";

    private static readonly Lazy<HelpPack> EmbeddedLazy = new(LoadEmbedded);

    private readonly Dictionary<string, SettingHelp> toolbar;
    private readonly Dictionary<string, TipText> tips;
    private readonly Dictionary<string, string> text;
    private readonly Dictionary<string, IReadOnlyList<string>> lines;
    private readonly Dictionary<string, IReadOnlyList<ValueHint>> valueHints;
    private readonly Dictionary<string, SettingHelp> settings;

    private HelpPack(Dictionary<string, SettingHelp> toolbar, Dictionary<string, TipText> tips, Dictionary<string, string> text,
        Dictionary<string, IReadOnlyList<string>> lines, Dictionary<string, IReadOnlyList<ValueHint>> valueHints,
        Dictionary<string, SettingHelp> settings)
    {
        this.toolbar = toolbar;
        this.tips = tips;
        this.text = text;
        this.lines = lines;
        this.valueHints = valueHints;
        this.settings = settings;
    }

    /// <summary>The bundled English pack, parsed once.</summary>
    public static HelpPack Embedded => EmbeddedLazy.Value;

    /// <summary>Parses a pack. Throws <see cref="HelpPackException"/> on any schema error.</summary>
    public static HelpPack Parse(string json)
    {
        ArgumentNullException.ThrowIfNull(json);
        HelpPackDto? dto;
        try
        {
            dto = JsonSerializer.Deserialize(json, ShellJsonContext.Help.HelpPackDto);
        }
        catch (JsonException ex)
        {
            throw new HelpPackException("The help pack is not valid: " + ex.Message, ex);
        }

        if (dto is null)
        {
            throw new HelpPackException("The help pack is empty.");
        }

        if (!string.Equals(dto.Schema, SchemaId, StringComparison.Ordinal))
        {
            throw new HelpPackException($"The help pack's schema is '{dto.Schema}', not '{SchemaId}'.");
        }

        var toolbar = new Dictionary<string, SettingHelp>(StringComparer.Ordinal);
        foreach (KeyValuePair<string, HelpEntryDto?> kv in dto.Toolbar ?? [])
        {
            toolbar[kv.Key] = ToHelp(kv.Value, "toolbar." + kv.Key);
        }

        var tips = new Dictionary<string, TipText>(StringComparer.Ordinal);
        foreach (KeyValuePair<string, TipDto?> kv in dto.Tips ?? [])
        {
            if (kv.Value is null || string.IsNullOrWhiteSpace(kv.Value.Title) || string.IsNullOrWhiteSpace(kv.Value.Text))
            {
                throw new HelpPackException($"tips.{kv.Key} needs a title and a text.");
            }

            tips[kv.Key] = new TipText(kv.Value.Title, kv.Value.Text);
        }

        var text = new Dictionary<string, string>(StringComparer.Ordinal);
        foreach (KeyValuePair<string, string?> kv in dto.Text ?? [])
        {
            text[kv.Key] = kv.Value ?? throw new HelpPackException($"text.{kv.Key} is null.");
        }

        var lines = new Dictionary<string, IReadOnlyList<string>>(StringComparer.Ordinal);
        foreach (KeyValuePair<string, List<string?>?> kv in dto.Lines ?? [])
        {
            if (kv.Value is null || kv.Value.Any(l => l is null))
            {
                throw new HelpPackException($"lines.{kv.Key} must be a list of strings.");
            }

            lines[kv.Key] = kv.Value.Select(l => l!).ToArray();
        }

        var hints = new Dictionary<string, IReadOnlyList<ValueHint>>(StringComparer.Ordinal);
        foreach (KeyValuePair<string, List<ValueHintDto?>?> kv in dto.ValueHints ?? [])
        {
            hints[kv.Key] = ToHints(kv.Value, kv.Key);
        }

        var settings = new Dictionary<string, SettingHelp>(StringComparer.Ordinal);
        foreach (KeyValuePair<string, HelpEntryDto?> kv in dto.Settings ?? [])
        {
            settings[kv.Key] = ToHelp(kv.Value, "settings." + kv.Key);
        }

        return new HelpPack(toolbar, tips, text, lines, hints, settings);
    }

    /// <summary>The help of a toolbar control (<see cref="ToolbarHelpIds"/>). <see cref="KeyNotFoundException"/> for an unknown id.</summary>
    public SettingHelp Toolbar(string id) =>
        toolbar.TryGetValue(id, out SettingHelp? h) ? h : throw new KeyNotFoundException($"The help pack has no toolbar help '{id}'.");

    /// <summary>A tip's title and text (<c>TipIds</c>). <see cref="KeyNotFoundException"/> for an unknown id.</summary>
    public TipText Tip(string id) =>
        tips.TryGetValue(id, out TipText? t) ? t : throw new KeyNotFoundException($"The help pack has no tip '{id}'.");

    /// <summary>A text entry (<see cref="HelpKeys"/>). <see cref="KeyNotFoundException"/> for an unknown key.</summary>
    public string Text(string key) =>
        text.TryGetValue(key, out string? t) ? t : throw new KeyNotFoundException($"The help pack has no text '{key}'.");

    /// <summary>A list of numbered steps (the <c>*Steps</c> keys of <see cref="HelpKeys"/>). <see cref="KeyNotFoundException"/> for an unknown key.</summary>
    public IReadOnlyList<string> Lines(string key) =>
        lines.TryGetValue(key, out IReadOnlyList<string>? l) ? l : throw new KeyNotFoundException($"The help pack has no lines '{key}'.");

    /// <summary>The value meanings of a setting: exact <c>owner/key</c>, else <c>source.*/key</c> for a source owner; empty if none.</summary>
    public IReadOnlyList<ValueHint> ValueHints(SettingId id)
    {
        if (valueHints.TryGetValue(id.ToString(), out IReadOnlyList<ValueHint>? exact))
        {
            return exact;
        }

        if (id.Owner.StartsWith("source.", StringComparison.Ordinal)
            && valueHints.TryGetValue(SourceWildcard + "/" + id.Key, out IReadOnlyList<ValueHint>? wild))
        {
            return wild;
        }

        return [];
    }

    /// <summary>The pack's per-setting override (the <c>settings</c> map), or null.</summary>
    public SettingHelp? Override(SettingId id) => settings.TryGetValue(id.ToString(), out SettingHelp? h) ? h : null;

    private static SettingHelp ToHelp(HelpEntryDto? e, string where)
    {
        if (e is null)
        {
            throw new HelpPackException(where + " is null.");
        }

        return new SettingHelp(e.Short ?? "", e.Detail ?? "", e.Effect ?? "", e.WhenToChange ?? "");
    }

    private static ValueHint[] ToHints(List<ValueHintDto?>? list, string key)
    {
        if (list is null)
        {
            throw new HelpPackException($"valueHints.{key} must be a list.");
        }

        var result = new ValueHint[list.Count];
        for (int i = 0; i < list.Count; i++)
        {
            ValueHintDto? h = list[i];
            if (h is null || string.IsNullOrWhiteSpace(h.Text))
            {
                throw new HelpPackException($"valueHints.{key}[{i}] needs a text.");
            }

            if (h.Below is null && i != list.Count - 1)
            {
                throw new HelpPackException($"valueHints.{key}[{i}]: only the last entry may have no upper bound.");
            }

            double below = h.Below ?? double.PositiveInfinity;
            if (double.IsNaN(below) || (i > 0 && below <= result[i - 1].Below))
            {
                throw new HelpPackException($"valueHints.{key}[{i}]: bounds must rise.");
            }

            result[i] = new ValueHint(below, h.Text);
        }

        return result;
    }

    private static HelpPack LoadEmbedded()
    {
        using Stream stream = typeof(HelpPack).Assembly.GetManifestResourceStream(ResourceName)
            ?? throw new HelpPackException($"The embedded help pack '{ResourceName}' is missing.");
        using var reader = new StreamReader(stream);
        return Parse(reader.ReadToEnd());
    }
}

/// <summary>The help pack file. Unknown members refuse the pack.</summary>
[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed class HelpPackDto
{
    [JsonPropertyName("schema")]
    public string? Schema { get; set; }

    [JsonPropertyName("toolbar")]
    public Dictionary<string, HelpEntryDto?>? Toolbar { get; set; }

    [JsonPropertyName("tips")]
    public Dictionary<string, TipDto?>? Tips { get; set; }

    [JsonPropertyName("text")]
    public Dictionary<string, string?>? Text { get; set; }

    [JsonPropertyName("lines")]
    public Dictionary<string, List<string?>?>? Lines { get; set; }

    [JsonPropertyName("valueHints")]
    public Dictionary<string, List<ValueHintDto?>?>? ValueHints { get; set; }

    [JsonPropertyName("settings")]
    public Dictionary<string, HelpEntryDto?>? Settings { get; set; }
}

/// <summary>The four help fields of a toolbar control or a setting override.</summary>
[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed class HelpEntryDto
{
    [JsonPropertyName("short")]
    public string? Short { get; set; }

    [JsonPropertyName("detail")]
    public string? Detail { get; set; }

    [JsonPropertyName("effect")]
    public string? Effect { get; set; }

    [JsonPropertyName("whenToChange")]
    public string? WhenToChange { get; set; }
}

/// <summary>A tip's title and text.</summary>
[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed class TipDto
{
    [JsonPropertyName("title")]
    public string? Title { get; set; }

    [JsonPropertyName("text")]
    public string? Text { get; set; }
}

/// <summary>One value meaning: <c>below</c> (null = +∞) and its text.</summary>
[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed class ValueHintDto
{
    [JsonPropertyName("below")]
    public double? Below { get; set; }

    [JsonPropertyName("text")]
    public string? Text { get; set; }
}
