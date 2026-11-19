// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using System.Text.Json.Serialization;

namespace ZeeSDR.Shell.Settings;

/// <summary>An entry of <c>zse_list_modules</c>. Unknown members are ignored.</summary>
internal sealed class ModuleDto
{
    [JsonPropertyName("name")]
    public string? Name { get; set; }

    [JsonPropertyName("instances")]
    public List<string?>? Instances { get; set; }

    [JsonPropertyName("instanceInfo")]
    public List<InstanceInfoDto?>? InstanceInfo { get; set; }
}

/// <summary>An <c>instanceInfo</c> entry of <c>zse_list_modules</c>.</summary>
internal sealed class InstanceInfoDto
{
    [JsonPropertyName("name")]
    public string? Name { get; set; }

    [JsonPropertyName("enabled")]
    public bool Enabled { get; set; } = true;
}

/// <summary>Source-generated (reflection-free) JSON metadata for the engine's untrusted JSON.</summary>
[JsonSourceGenerationOptions(PropertyNameCaseInsensitive = false, NumberHandling = JsonNumberHandling.Strict)]
[JsonSerializable(typeof(List<ModuleDto>))]
[JsonSerializable(typeof(Dictionary<string, JsonElement>))]
[JsonSerializable(typeof(JsonElement))]
[JsonSerializable(typeof(ZeeSDR.Shell.Help.HelpPackDto))]
internal sealed partial class ShellJsonContext : JsonSerializerContext
{
    /// <summary>A context whose reader depth is capped at 64 (engine JSON is untrusted).</summary>
    public static ShellJsonContext Bounded { get; } = new(new JsonSerializerOptions
    {
        MaxDepth = SchemaParser.MaxDepth,
        NumberHandling = JsonNumberHandling.Strict,
    });

    /// <summary>A context for the bundled help pack (<c>MaxDepth</c> 16, strict numbers).</summary>
    public static ShellJsonContext Help { get; } = new(new JsonSerializerOptions
    {
        MaxDepth = ZeeSDR.Shell.Help.HelpPack.MaxDepth,
        NumberHandling = JsonNumberHandling.Strict,
    });
}
