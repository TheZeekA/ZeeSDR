// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Help;

/// <summary>
/// The sentences that view models and appliers (which have no help pack of their own) show the user, read from the pack
/// the app runs with (<see cref="HelpPack.Current"/>: the language chosen at startup, English in unit tests). Keys are
/// <see cref="HelpKeys"/> constants; values with <c>{name}</c> tokens are filled with <see cref="TextTemplate"/>.
/// </summary>
public static class ShellText
{
    /// <summary>The text of <paramref name="key"/> in the current pack.</summary>
    public static string Get(string key) => HelpPack.Current.Text(key);

    /// <summary>The text of <paramref name="key"/> with its <c>{name}</c> tokens replaced.</summary>
    public static string Fill(string key, params (string Name, string Value)[] args) =>
        TextTemplate.Fill(HelpPack.Current.Text(key), args);
}
