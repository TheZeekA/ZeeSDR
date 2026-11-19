// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Settings;

/// <summary>Chooses the control for a descriptor.</summary>
public static class ControlKindMapper
{
    private const int MaxSegments = 3;
    private const int MaxSegmentLabel = 12;

    public static ControlKind Map(SettingDescriptor d)
    {
        ArgumentNullException.ThrowIfNull(d);
        if (d.ReadOnly)
        {
            return ControlKind.Readout;
        }

        if (d.Type == SettingType.Action)
        {
            return ControlKind.Action;
        }

        if (d.Type == SettingType.Unknown)
        {
            return ControlKind.Unsupported;
        }

        switch (d.Type)
        {
            case SettingType.Bool:
                return ControlKind.Toggle;
            case SettingType.Frequency:
                return ControlKind.Frequency;
            case SettingType.String:
            case SettingType.Folder: // a typed path until the folder picker (Phase 3a Task 11)
                return ControlKind.Text;
            case SettingType.File:
                return ControlKind.File;
            case SettingType.Color:
                return ControlKind.Color;
            case SettingType.Enum:
                bool segments = d.Options.Count is >= 1 and <= MaxSegments
                    && d.Options.All(o => o.Label.Length <= MaxSegmentLabel);
                return segments ? ControlKind.Segmented : ControlKind.Choice;
            case SettingType.Float:
                if (!(d.Min < d.Max))
                {
                    return ControlKind.Number;
                }

                return d.Unit.Length == 0 && d.Min == 0 && d.Max == 1 ? ControlKind.Percent : ControlKind.Slider;
            case SettingType.Int:
                return ControlKind.Number;
            default:
                return ControlKind.Unsupported;
        }
    }
}
