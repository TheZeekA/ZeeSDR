// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Xaml.Controls;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Views;

/// <summary>The status bar under the waterfall. Set <see cref="ViewModel"/> once.</summary>
public sealed partial class StatusBar : UserControl
{
    private StatusBarViewModel viewModel = null!;

    public StatusBar()
    {
        InitializeComponent();
    }

    public StatusBarViewModel ViewModel
    {
        get => viewModel;
        set
        {
            viewModel = value ?? throw new ArgumentNullException(nameof(value));
            Bindings.Update();
        }
    }
}
