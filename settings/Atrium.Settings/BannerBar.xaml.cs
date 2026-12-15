using System.Numerics;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Animation;

namespace Atrium.Settings;

/// <summary>CONTROLS.md Banner: R16 Card, 1px Border, 20-box severity icon, 240 ms drop-8 fade-in, 4 s auto-dismiss for info/success.</summary>
public sealed partial class BannerBar : UserControl
{
    private readonly DispatcherTimer _dismiss;
    private bool _open, _hovered;
    private int _animGen;

    public BannerBar()
    {
        InitializeComponent();
        Card.Shadow = new ThemeShadow();
        Card.Translation = new Vector3(0, 0, 16);
        _dismiss = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(Design.ControlBannerDismiss) };
        _dismiss.Tick += (_, _) =>
        {
            _dismiss.Stop();
            if (!_hovered) IsOpen = false;
        };
        Loaded += (_, _) => Loc.Localize(this);
    }

    public InfoBarSeverity Severity
    {
        get;
        set
        {
            field = value;
            ApplySeverity();
        }
    } = InfoBarSeverity.Informational;

    public string Title
    {
        get => TitleRun.Text;
        set
        {
            TitleRun.Text = value ?? "";
            SyncGap();
        }
    }

    public string Message
    {
        get => MessageRun.Text;
        set
        {
            MessageRun.Text = value ?? "";
            SyncGap();
        }
    }

    public bool IsOpen
    {
        get => _open;
        set
        {
            if (value) Open();
            else Close();
        }
    }

    private void SyncGap() =>
        GapRun.Text = !string.IsNullOrEmpty(TitleRun.Text) && !string.IsNullOrEmpty(MessageRun.Text) ? "  " : "";

    private void ApplySeverity()
    {
        Glyph.Icon = Severity == InfoBarSeverity.Success ? Icon.Check : Icon.InfoCircle;
        Glyph.Foreground = Severity switch
        {
            InfoBarSeverity.Success => Tokens.Brush("GreenBrush"),
            InfoBarSeverity.Warning => Tokens.Brush("OrangeBrush"),
            InfoBarSeverity.Error => Tokens.Brush("RedBrush"),
            _ => Tokens.Brush("AccentBrush"),
        };
    }

    private bool AutoDismisses => Severity is InfoBarSeverity.Informational or InfoBarSeverity.Success;

    private void Open()
    {
        _open = true;
        int gen = ++_animGen;
        _dismiss.Stop();
        ApplySeverity();
        Card.Visibility = Visibility.Visible;

        var ease = new CubicEase { EasingMode = EasingMode.EaseOut };
        var dur = new Duration(TimeSpan.FromMilliseconds(240));
        var sb = new Storyboard();

        var drop = new DoubleAnimation { From = -8, To = 0, Duration = dur, EasingFunction = ease };
        Storyboard.SetTarget(drop, Slide);
        Storyboard.SetTargetProperty(drop, "Y");
        sb.Children.Add(drop);

        var fade = new DoubleAnimation { From = 0, To = 1, Duration = dur, EasingFunction = ease };
        Storyboard.SetTarget(fade, Card);
        Storyboard.SetTargetProperty(fade, "Opacity");
        sb.Children.Add(fade);
        sb.Begin();

        if (AutoDismisses && !_hovered && gen == _animGen) _dismiss.Start();
    }

    private void Close()
    {
        if (!_open) return;
        _open = false;
        int gen = ++_animGen;
        _dismiss.Stop();

        var sb = new Storyboard();
        var fade = new DoubleAnimation { To = 0, Duration = new Duration(TimeSpan.FromMilliseconds(160)) };
        Storyboard.SetTarget(fade, Card);
        Storyboard.SetTargetProperty(fade, "Opacity");
        sb.Children.Add(fade);
        sb.Completed += (_, _) =>
        {
            if (gen == _animGen && !_open) Card.Visibility = Visibility.Collapsed;
        };
        sb.Begin();
    }

    private void OnCloseClicked(object sender, RoutedEventArgs e) => IsOpen = false;

    private void OnPointerEntered(object sender, PointerRoutedEventArgs e)
    {
        _hovered = true;
        _dismiss.Stop();
    }

    private void OnPointerExited(object sender, PointerRoutedEventArgs e)
    {
        _hovered = false;
        if (_open && AutoDismisses) _dismiss.Start();
    }
}
