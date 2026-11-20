// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Xaml.Markup;
using ZeeSDR.Shell.Help;

namespace ZeeSDR.App.Localization;

/// <summary>
/// <c>{loc:S Key=toolbar.record}</c>: the help pack's text for a key (5a P5), so no English literal sits in XAML. A key the
/// pack lacks shows as <c>⟦key⟧</c> and is logged once per use.
/// </summary>
[MarkupExtensionReturnType(ReturnType = typeof(string))]
public sealed partial class S : MarkupExtension
{
    /// <summary>Where a missing key is reported (the app's log). Null drops it.</summary>
    public static Action<string>? Log { get; set; }

    public string Key { get; set; } = "";

    /// <summary>The text for <paramref name="key"/> from <see cref="HelpPack.Current"/>, or <c>⟦key⟧</c>.</summary>
    public static string Text(string key)
    {
        try
        {
            return HelpPack.Current.Text(key);
        }
        catch (KeyNotFoundException)
        {
            Log?.Invoke($"The help pack has no text '{key}'.");
            return "⟦" + key + "⟧";
        }
    }

    /// <summary>The template for <paramref name="key"/> filled with <paramref name="args"/> (<see cref="TextTemplate.Fill"/>).</summary>
    public static string Fill(string key, params (string Name, string Value)[] args) => TextTemplate.Fill(Text(key), args);

    protected override object ProvideValue() => Text(Key);
}
