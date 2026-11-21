// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.App.Controls;

/// <summary>A "Related" link of a help card: the related setting's label and what choosing it does.</summary>
public sealed record HelpLink(string Key, string Label, Action Go);

/// <summary>
/// The content of a help flyout (plan P3): the title (<c>TitleTextBlockStyle</c>), then "What it does" (detail), "What
/// changing it does" (effect), "When to change it", the choices with their help, an illustration where one exists, and the
/// "Related" links. Empty parts are left out. At most 360 DIP wide. UI thread only.
/// </summary>
public sealed partial class HelpCard : UserControl
{
    private readonly StringBuilder text = new();

    public HelpCard()
    {
        InitializeComponent();
    }

    /// <summary>Raised when a "Related" link is chosen, before the link's action runs (the presenter closes the flyout).</summary>
    public event Action<HelpLink>? LinkChosen;

    /// <summary>Everything the card shows, as plain text (the self-test reads it).</summary>
    public string Text => text.ToString();

    /// <summary>The first "Related" link, or null when there is none.</summary>
    public HyperlinkButton? FirstLink { get; private set; }

    /// <summary>
    /// Fills the card once. <paramref name="options"/> are an enum's choices (label and help); <paramref name="links"/>
    /// only links the caller has checked the user can reach (R23).
    /// </summary>
    public void Fill(string title, SettingHelp help, IReadOnlyList<SettingOption> options, IReadOnlyList<HelpLink> links, UIElement? illustration)
    {
        ArgumentNullException.ThrowIfNull(title);
        ArgumentNullException.ThrowIfNull(help);
        ArgumentNullException.ThrowIfNull(options);
        ArgumentNullException.ThrowIfNull(links);

        TitleText.Text = title;
        AutomationProperties.SetName(this, Localization.S.Fill(HelpKeys.HelpCardName, ("title", title)));
        text.Clear().Append(title);

        if (help.Short.Length > 0 && help.Detail.Length == 0)
        {
            AddParagraph(help.Short); // a toolbar entry or a short-only setting still says something
        }

        AddSection("What it does", help.Detail);
        if (illustration is not null)
        {
            Body.Children.Add(illustration);
        }

        AddSection("What changing it does", help.Effect);
        AddSection("When to change it", help.WhenToChange);

        SettingOption[] withHelp = [.. options.Where(o => !string.IsNullOrWhiteSpace(o.Help))];
        if (withHelp.Length > 0)
        {
            AddHeading("Choices");
            var list = new StackPanel { Spacing = 4 };
            foreach (SettingOption o in withHelp)
            {
                var line = new TextBlock { TextWrapping = TextWrapping.Wrap, IsTextSelectionEnabled = false };
                line.Inlines.Add(new Microsoft.UI.Xaml.Documents.Run { Text = o.Label, FontWeight = Microsoft.UI.Text.FontWeights.SemiBold });
                line.Inlines.Add(new Microsoft.UI.Xaml.Documents.Run { Text = ": " + o.Help });
                AutomationProperties.SetName(line, o.Label + ": " + o.Help);
                list.Children.Add(line);
                text.Append('\n').Append(o.Label).Append(": ").Append(o.Help);
            }

            Body.Children.Add(list);
        }

        if (links.Count > 0)
        {
            AddHeading("Related");
            var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 4 };
            foreach (HelpLink link in links)
            {
                var button = new HyperlinkButton { Content = link.Label, Padding = new Thickness(4, 2, 4, 2) };
                AutomationProperties.SetAutomationId(button, AutomationIds.HelpLink(link.Key));
                AutomationProperties.SetName(button, link.Label);
                HelpLink chosen = link;
                button.Click += (_, _) => LinkChosen?.Invoke(chosen);
                FirstLink ??= button;
                row.Children.Add(button);
                text.Append('\n').Append(link.Label);
            }

            FirstLink!.IsTabStop = true;
            Body.Children.Add(row);
        }
    }

    private void AddSection(string heading, string body)
    {
        if (string.IsNullOrWhiteSpace(body))
        {
            return;
        }

        AddHeading(heading);
        AddParagraph(body);
    }

    private void AddHeading(string heading)
    {
        Body.Children.Add(new TextBlock
        {
            Text = heading,
            Style = (Style)Application.Current.Resources["BodyStrongTextBlockStyle"],
            Margin = new Thickness(0, 2, 0, -6),
        });
        text.Append('\n').Append(heading);
    }

    private void AddParagraph(string body)
    {
        Body.Children.Add(new TextBlock { Text = body, TextWrapping = TextWrapping.Wrap });
        text.Append('\n').Append(body);
    }
}
