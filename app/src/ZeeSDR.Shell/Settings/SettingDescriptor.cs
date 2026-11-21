// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;

// The member names mirror the engine ABI type names ("int", "float", "string") and help key "short"; the shared contract fixes them.
#pragma warning disable CA1720

namespace ZeeSDR.Shell.Settings;

/// <summary>The value type of a setting (the descriptor's <c>type</c>). <see cref="Unknown"/> keeps the raw name in <c>RawType</c>.</summary>
public enum SettingType { Bool, Int, Float, Enum, Frequency, String, File, Action, Color, Unknown, Folder }

/// <summary>Whether a setting is shown in Simple mode.</summary>
public enum Tier { Simple, Advanced }

/// <summary>The identity of one setting: its owner (for example <c>source.RTL-SDR</c>) and its key.</summary>
public readonly record struct SettingId(string Owner, string Key)
{
    public override string ToString() => $"{Owner}/{Key}";
}

/// <summary>The four help texts of a setting. Missing ones are empty strings.</summary>
public sealed record SettingHelp(string Short, string Detail, string Effect, string WhenToChange)
{
    public static SettingHelp Empty { get; } = new("", "", "", "");
}

/// <summary>One choice of an enum setting.</summary>
public sealed record SettingOption(string Value, string Label, string Help);

/// <summary>A setting as its owner describes it. The shell builds the UI from this and nothing else.</summary>
public sealed record SettingDescriptor(
    SettingId Id,
    string Group,
    string Label,
    string Unit,
    SettingType Type,
    string RawType,
    double Min,
    double Max,
    double Step,
    IReadOnlyList<SettingOption> Options,
    JsonElement Default,
    Tier Tier,
    string VisibleWhen,
    SettingHelp Help,
    IReadOnlyList<string> Related,
    bool Visible,
    bool ReadOnly,
    IReadOnlyList<string> FileExtensions);

/// <summary>The kind of control a descriptor maps to (chosen by <c>ControlKindMapper</c>).</summary>
public enum ControlKind
{
    Toggle,
    Number,
    Slider,
    Percent,
    Choice,
    Segmented,
    Frequency,
    Text,
    File,
    Folder,
    Action,
    Color,
    Readout,
    Unsupported,
}
