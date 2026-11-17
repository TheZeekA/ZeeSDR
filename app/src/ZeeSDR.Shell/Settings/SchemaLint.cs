// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Settings;

/// <summary>Checks descriptors for the help texts spec 6.1 requires.</summary>
public static class SchemaLint
{
    /// <summary>The problems found: every setting needs <c>Help.Short</c>; simple, editable ones also need the other three.</summary>
    public static IReadOnlyList<string> Check(IEnumerable<SettingDescriptor> d)
    {
        ArgumentNullException.ThrowIfNull(d);
        var problems = new List<string>();
        foreach (SettingDescriptor s in d)
        {
            if (string.IsNullOrWhiteSpace(s.Help.Short))
            {
                problems.Add($"{s.Id}: help.short is empty");
            }

            if (s.Tier == Tier.Simple && !s.ReadOnly)
            {
                if (string.IsNullOrWhiteSpace(s.Help.Detail))
                {
                    problems.Add($"{s.Id}: help.detail is empty (simple setting)");
                }

                if (string.IsNullOrWhiteSpace(s.Help.Effect))
                {
                    problems.Add($"{s.Id}: help.effect is empty (simple setting)");
                }

                if (string.IsNullOrWhiteSpace(s.Help.WhenToChange))
                {
                    problems.Add($"{s.Id}: help.whenToChange is empty (simple setting)");
                }
            }
        }

        return problems;
    }
}
