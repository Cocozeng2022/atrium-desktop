using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;

namespace Atrium.Settings;

/// <summary>Shared trailing move-up, move-down, and remove buttons for grouped list rows.</summary>
public sealed partial class ListReorderButtons : UserControl
{
    public static readonly DependencyProperty CanUpProperty =
        DependencyProperty.Register(nameof(CanUp), typeof(bool), typeof(ListReorderButtons),
            new PropertyMetadata(false, (d, e) => ((ListReorderButtons)d).UpButton.IsEnabled = (bool)e.NewValue));

    public static readonly DependencyProperty CanDownProperty =
        DependencyProperty.Register(nameof(CanDown), typeof(bool), typeof(ListReorderButtons),
            new PropertyMetadata(false, (d, e) => ((ListReorderButtons)d).DownButton.IsEnabled = (bool)e.NewValue));

    public static readonly DependencyProperty UpNameProperty =
        DependencyProperty.Register(nameof(UpName), typeof(string), typeof(ListReorderButtons),
            new PropertyMetadata("", (d, e) => AutomationProperties.SetName(((ListReorderButtons)d).UpButton, (string?)e.NewValue ?? "")));

    public static readonly DependencyProperty DownNameProperty =
        DependencyProperty.Register(nameof(DownName), typeof(string), typeof(ListReorderButtons),
            new PropertyMetadata("", (d, e) => AutomationProperties.SetName(((ListReorderButtons)d).DownButton, (string?)e.NewValue ?? "")));

    public static readonly DependencyProperty RemoveNameProperty =
        DependencyProperty.Register(nameof(RemoveName), typeof(string), typeof(ListReorderButtons),
            new PropertyMetadata("", (d, e) => AutomationProperties.SetName(((ListReorderButtons)d).RemoveButton, (string?)e.NewValue ?? "")));

    public ListReorderButtons()
    {
        InitializeComponent();
        Loaded += (_, _) => Loc.Localize(this);
    }

    public bool CanUp { get => (bool)GetValue(CanUpProperty); set => SetValue(CanUpProperty, value); }
    public bool CanDown { get => (bool)GetValue(CanDownProperty); set => SetValue(CanDownProperty, value); }
    public string UpName { get => (string)GetValue(UpNameProperty); set => SetValue(UpNameProperty, value); }
    public string DownName { get => (string)GetValue(DownNameProperty); set => SetValue(DownNameProperty, value); }
    public string RemoveName { get => (string)GetValue(RemoveNameProperty); set => SetValue(RemoveNameProperty, value); }

    public event RoutedEventHandler? MoveUp;
    public event RoutedEventHandler? MoveDown;
    public event RoutedEventHandler? Remove;

    private void OnMoveUp(object sender, RoutedEventArgs e) => MoveUp?.Invoke(sender, e);
    private void OnMoveDown(object sender, RoutedEventArgs e) => MoveDown?.Invoke(sender, e);
    private void OnRemove(object sender, RoutedEventArgs e) => Remove?.Invoke(sender, e);
}
