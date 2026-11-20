// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using ZeeSDR.Shell.Bookmarks;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Views;

/// <summary>
/// "Add a starter list": every shipped channel list (the PC's region first) with its description, size and an Add
/// button that copies it into your lists. Nothing is added unless you press Add. Opened through <c>DialogGate</c>.
/// </summary>
public sealed class StarterListsDialog : ContentDialog
{
    public StarterListsDialog(BookmarksViewModel vm)
    {
        ArgumentNullException.ThrowIfNull(vm);
        Title = Localization.S.Text(HelpKeys.StarterListsTitle);
        CloseButtonText = Localization.S.Text(HelpKeys.CommonClose);
        AutomationProperties.SetAutomationId(this, AutomationIds.StarterListsDialog);
        var rows = new StackPanel { Spacing = 10, MinWidth = 360 };
        rows.Children.Add(new TextBlock
        {
            TextWrapping = TextWrapping.Wrap,
            Text = Localization.S.Text(HelpKeys.StarterListsIntro),
        });
        IReadOnlyList<StarterList> choices = vm.StarterChoices;
        if (choices.Count == 0)
        {
            rows.Children.Add(new TextBlock { Text = Localization.S.Text(HelpKeys.StarterListsNone) });
        }

        foreach (StarterList s in choices)
        {
            bool have = vm.Lists.Any(l => string.Equals(l.Name, s.List.Name, StringComparison.OrdinalIgnoreCase));
            var add = new Button { Content = Localization.S.Text(have ? HelpKeys.CommonAdded : HelpKeys.CommonAdd), IsEnabled = !have, VerticalAlignment = VerticalAlignment.Center };
            AutomationProperties.SetName(add, Localization.S.Fill(HelpKeys.StarterListsAddName, ("title", s.Title)));
            StarterList chosen = s;
            add.Click += (_, _) =>
            {
                vm.AddStarterCommand.Execute(chosen);
                add.Content = Localization.S.Text(HelpKeys.CommonAdded);
                add.IsEnabled = false;
            };
            var text = new StackPanel
            {
                Children =
                {
                    new TextBlock { Text = s.Title, Style = (Style)Application.Current.Resources["BodyStrongTextBlockStyle"] },
                    new TextBlock
                    {
                        Text = Localization.S.Fill(HelpKeys.StarterListsChannels, ("description", s.Description), ("n", s.List.Bookmarks.Count.ToString(System.Globalization.CultureInfo.InvariantCulture))),
                        TextWrapping = TextWrapping.Wrap,
                        Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
                    },
                },
            };
            var g = new Grid { ColumnSpacing = 8 };
            g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            g.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            Grid.SetColumn(add, 1);
            g.Children.Add(text);
            g.Children.Add(add);
            rows.Children.Add(g);
        }

        Content = new ScrollViewer { Content = rows, MaxHeight = 420 };
    }
}
