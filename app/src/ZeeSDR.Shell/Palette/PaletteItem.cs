// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.Shell.Palette;

/// <summary>What a palette row is. The numeric values are the <c>KindRank</c> tie order.</summary>
public enum PaletteItemKind { Frequency, Mode, Setting, Option, Action, Bookmark, Band }

/// <summary>One row of the command palette.</summary>
/// <param name="Kind">What the row is.</param>
/// <param name="Title">The text shown, and matched first.</param>
/// <param name="Subtitle">The smaller line under it.</param>
/// <param name="SearchText">Extra words matched when the title does not match.</param>
/// <param name="KindRank">The tie order: Frequency 0, Mode 1, Setting 2, Option 3, Action 4, Bookmark 5, Band 6.</param>
/// <param name="Execute">Runs the choice.</param>
/// <param name="Setting">The setting a Setting or Option row belongs to.</param>
public sealed record PaletteItem(PaletteItemKind Kind, string Title, string Subtitle, string SearchText, int KindRank, Func<Task> Execute,
    SettingId? Setting = null);

/// <summary>A built-in command: its title, extra search words and what it does.</summary>
public sealed record PaletteAction(string Title, string Keywords, Func<Task> Execute);
