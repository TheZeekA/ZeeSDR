// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.Shell.Engine;

/// <summary>A module instance as <c>zse_list_modules</c> reports it: its module, its name and whether it is on.</summary>
public sealed record ModuleInstanceInfo(string Module, string Instance, bool Enabled)
{
    /// <summary>
    /// The instances of a <c>zse_list_modules</c> reply (untrusted JSON, at most <see cref="SchemaParser.MaxBytes"/>):
    /// each module's <c>instanceInfo</c>, or for the ABI v1 shape without it, every listed instance as enabled.
    /// Null when the reply isn't readable; <paramref name="problem"/> then says why.
    /// </summary>
    public static IReadOnlyList<ModuleInstanceInfo>? Parse(string? json, out string? problem)
    {
        problem = null;
        if (string.IsNullOrEmpty(json))
        {
            problem = "the module list is empty";
            return null;
        }

        if (json.Length > SchemaParser.MaxBytes)
        {
            problem = "the module list is too large";
            return null;
        }

        List<ModuleDto>? modules;
        try
        {
            modules = JsonSerializer.Deserialize(json, ShellJsonContext.Bounded.ListModuleDto);
        }
        catch (JsonException ex)
        {
            problem = "the module list is not valid: " + ex.Message;
            return null;
        }

        var list = new List<ModuleInstanceInfo>();
        foreach (ModuleDto? m in modules ?? [])
        {
            if (m?.Name is not { Length: > 0 } module)
            {
                continue;
            }

            if (m.InstanceInfo is { } info)
            {
                foreach (InstanceInfoDto? i in info)
                {
                    if (i is { Name: { Length: > 0 } name })
                    {
                        list.Add(new ModuleInstanceInfo(module, name, i.Enabled));
                    }
                }
            }
            else
            {
                foreach (string? name in m.Instances ?? [])
                {
                    if (!string.IsNullOrEmpty(name))
                    {
                        list.Add(new ModuleInstanceInfo(module, name, true)); // ABI v1 shape: every listed instance is on
                    }
                }
            }
        }

        return list;
    }
}
