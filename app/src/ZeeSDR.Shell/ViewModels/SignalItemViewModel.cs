// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Signals;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>
/// One row of the found-signals list: the signal, its row text (<c>signals.row</c>), the name it is known by (a
/// bookmark's, else the band's, else none) and the sentence a screen reader gets when it is tuned to. Immutable: a
/// changed signal makes a new row.
/// </summary>
public sealed class SignalItemViewModel
{
    public SignalItemViewModel(DetectedSignal signal, string frequencyText, string strengthText, string widthText, string? guessText, string? name,
        string text, string announcement)
    {
        Signal = signal ?? throw new ArgumentNullException(nameof(signal));
        FrequencyText = frequencyText;
        StrengthText = strengthText;
        WidthText = widthText;
        GuessText = guessText;
        Name = name;
        Text = text;
        Announcement = announcement;
    }

    public DetectedSignal Signal { get; }

    public uint Id => Signal.Id;

    public double Hz => Signal.Hz;

    public bool IsActive => Signal.Active;

    public string FrequencyText { get; }

    public string StrengthText { get; }

    public string WidthText { get; }

    /// <summary>The guessed kind ("likely FM broadcast radio"), or null.</summary>
    public string? GuessText { get; }

    /// <summary>The bookmark or band the signal is in, or null.</summary>
    public string? Name { get; }

    /// <summary>The row as one sentence: frequency, strength, width and guess.</summary>
    public string Text { get; }

    /// <summary>What is announced after a Tune, Next or Previous to this signal.</summary>
    public string Announcement { get; }
}
