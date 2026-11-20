// SPDX-License-Identifier: GPL-3.0-or-later
using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Views;

/// <summary>
/// The Add/Edit bookmark dialog over a <see cref="BookmarkEditorViewModel"/>: name, frequency, mode, bandwidth, list
/// (type a new name to create one) and notes. Save stays enabled only while the fields are valid; a refused save (a
/// duplicate) keeps the dialog open with the reason. Opened through <c>DialogGate</c>. UI thread only.
/// </summary>
public sealed class BookmarkEditDialog : ContentDialog
{
    private readonly BookmarkEditorViewModel editor;
    private readonly TextBlock error;
    private readonly TextBox name;
    private readonly TextBox frequency;
    private readonly TextBox bandwidth;
    private readonly TextBox notes;
    private readonly ComboBox list;
    private bool saved;

    public BookmarkEditDialog(BookmarkEditorViewModel editor)
    {
        this.editor = editor ?? throw new ArgumentNullException(nameof(editor));
        Title = Localization.S.Text(editor.Existing is null ? HelpKeys.BookmarkEditTitleAdd : HelpKeys.BookmarkEditTitleEdit);
        PrimaryButtonText = Localization.S.Text(HelpKeys.CommonSave);
        CloseButtonText = Localization.S.Text(HelpKeys.CommonCancel);
        DefaultButton = ContentDialogButton.Primary;
        AutomationProperties.SetAutomationId(this, AutomationIds.BookmarkEditDialog);

        name = Box(Localization.S.Text(HelpKeys.BookmarkEditName), editor.Name, AutomationIds.BookmarkEditName, t => editor.Name = t);
        frequency = Box(Localization.S.Text(HelpKeys.BookmarkEditFrequency), editor.FrequencyText, AutomationIds.BookmarkEditFrequency, t => editor.FrequencyText = t);
        ToolTipService.SetToolTip(frequency, Localization.S.Text(HelpKeys.BookmarkEditFrequencyHint));
        var mode = new ComboBox { Header = Localization.S.Text(HelpKeys.BookmarkEditMode), HorizontalAlignment = HorizontalAlignment.Stretch };
        foreach (string m in editor.ModeChoices)
        {
            mode.Items.Add(m.Length == 0 ? Localization.S.Text(HelpKeys.BookmarkEditKeepMode) : m);
        }

        mode.SelectedIndex = Math.Max(0, editor.ModeChoices.ToList().IndexOf(editor.Mode));
        mode.SelectionChanged += (_, _) => editor.Mode = mode.SelectedIndex > 0 ? editor.ModeChoices[mode.SelectedIndex] : "";
        AutomationProperties.SetName(mode, Localization.S.Text(HelpKeys.BookmarkEditMode));
        bandwidth = Box(Localization.S.Text(HelpKeys.BookmarkEditBandwidth), editor.BandwidthText, null, t => editor.BandwidthText = t);
        ToolTipService.SetToolTip(bandwidth, Localization.S.Text(HelpKeys.BookmarkEditBandwidthHint));
        list = new ComboBox { Header = Localization.S.Text(HelpKeys.BookmarkEditList), IsEditable = true, HorizontalAlignment = HorizontalAlignment.Stretch, Text = editor.List };
        foreach (string l in editor.ListNames)
        {
            list.Items.Add(l);
        }

        list.SelectionChanged += (_, _) =>
        {
            if (list.SelectedItem is string s)
            {
                editor.List = s;
            }
        };
        list.TextSubmitted += (_, a) => editor.List = a.Text;
        AutomationProperties.SetName(list, Localization.S.Text(HelpKeys.BookmarkEditList));
        ToolTipService.SetToolTip(list, Localization.S.Text(HelpKeys.BookmarkEditListHint));
        notes = Box(Localization.S.Text(HelpKeys.BookmarkEditNotes), editor.Notes, null, t => editor.Notes = t);
        notes.AcceptsReturn = true;
        notes.TextWrapping = TextWrapping.Wrap;
        notes.MaxLength = 500;
        notes.MaxHeight = 96;
        error = new TextBlock
        {
            TextWrapping = TextWrapping.Wrap,
            Foreground = (Brush)Application.Current.Resources["SystemFillColorCriticalBrush"],
        };
        AutomationProperties.SetLiveSetting(error, Microsoft.UI.Xaml.Automation.Peers.AutomationLiveSetting.Polite);
        Content = new ScrollViewer
        {
            Content = new StackPanel { Spacing = 8, MinWidth = 320, Children = { name, frequency, mode, bandwidth, list, notes, error } },
        };

        editor.PropertyChanged += OnEditorChanged;
        Closed += (_, _) => editor.PropertyChanged -= OnEditorChanged;
        Closing += OnClosing;
        Opened += (_, _) =>
        {
            NameThePrimaryButton(this);
            name.Focus(FocusState.Programmatic);
            name.SelectAll();
        };
        Sync();
    }

    /// <summary>Where a refused save is logged.</summary>
    public Action<string>? Log { get; set; }

    /// <summary>Gives the dialog's Save button the automation id the UI tests look for.</summary>
    private static void NameThePrimaryButton(DependencyObject root)
    {
        int n = VisualTreeHelper.GetChildrenCount(root);
        for (int i = 0; i < n; i++)
        {
            DependencyObject child = VisualTreeHelper.GetChild(root, i);
            if (child is Button { Name: "PrimaryButton" } b)
            {
                AutomationProperties.SetAutomationId(b, AutomationIds.BookmarkEditSave);
                return;
            }

            NameThePrimaryButton(child);
        }
    }

    private static TextBox Box(string header, string text, string? id, Action<string> changed)
    {
        var t = new TextBox { Header = header, Text = text };
        AutomationProperties.SetName(t, header);
        if (id is not null)
        {
            AutomationProperties.SetAutomationId(t, id);
        }

        t.TextChanged += (_, _) => changed(t.Text);
        return t;
    }

    private void OnEditorChanged(object? sender, PropertyChangedEventArgs e) => Sync();

    private void Sync()
    {
        IsPrimaryButtonEnabled = editor.CanSave;
        error.Text = editor.Error ?? "";
        error.Visibility = string.IsNullOrEmpty(editor.Error) ? Visibility.Collapsed : Visibility.Visible;
    }

    /// <summary>
    /// Saves on a close with the Primary result (the Save button, or Enter on the default button). The fields are read
    /// from the boxes first: WinUI raises TextChanged after the input, so text typed just before Enter may not have
    /// reached the editor yet. A refused save keeps the dialog open with the reason.
    /// </summary>
    private void OnClosing(ContentDialog sender, ContentDialogClosingEventArgs args)
    {
        if (args.Result != ContentDialogResult.Primary || saved)
        {
            return;
        }

        editor.Name = name.Text;
        editor.FrequencyText = frequency.Text;
        editor.BandwidthText = bandwidth.Text;
        editor.Notes = notes.Text;
        if (!string.IsNullOrWhiteSpace(list.Text))
        {
            editor.List = list.Text; // a typed name not yet submitted
        }

        if (editor.Save() is null)
        {
            Log?.Invoke("bookmark editor: save refused: " + editor.Error);
            args.Cancel = true; // stay open with the reason
            Sync();
            return;
        }

        saved = true;
    }
}
