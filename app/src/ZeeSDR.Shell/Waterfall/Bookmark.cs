// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Waterfall;

/// <summary>A bookmark: an absolute frequency, with an optional bandwidth and mode, in a named list.</summary>
public sealed record Bookmark(string Name, double FrequencyHz, double? BandwidthHz, string? Mode, string List);
