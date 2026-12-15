using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Animation;
using Windows.Foundation;

namespace Atrium.Settings;

/// <summary>CONTROLS.md Disclosure animation: 240 ms Ease Out chevron rotation, height, and opacity.</summary>
internal static class DisclosureAnimator
{
    public static void Toggle(Border host, FrameworkElement content, RotateTransform chevron, bool open)
    {
        var duration = new Duration(TimeSpan.FromMilliseconds(Design.ControlDisclosureDuration));
        var ease = new CubicEase { EasingMode = EasingMode.EaseOut };

        var sb = new Storyboard();
        var rot = new DoubleAnimation { To = open ? 180 : 0, Duration = duration, EasingFunction = ease };
        Storyboard.SetTarget(rot, chevron);
        Storyboard.SetTargetProperty(rot, "Angle");
        sb.Children.Add(rot);

        if (open)
        {
            host.Visibility = Visibility.Visible;
            double width = host.ActualWidth > 0 ? host.ActualWidth : (host.Parent is FrameworkElement p && p.ActualWidth > 0 ? p.ActualWidth : 320);
            content.Measure(new Size(width, double.PositiveInfinity));
            double targetH = content.DesiredSize.Height;
            double fromH = host.ActualHeight > 0 && !double.IsNaN(host.Height) ? host.Height : 0;
            host.Height = fromH;
            var grow = new DoubleAnimation { From = fromH, To = targetH, Duration = duration, EasingFunction = ease, EnableDependentAnimation = true };
            Storyboard.SetTarget(grow, host);
            Storyboard.SetTargetProperty(grow, "Height");
            sb.Children.Add(grow);

            var fade = new DoubleAnimation { From = host.Opacity, To = 1, Duration = duration, EasingFunction = ease };
            Storyboard.SetTarget(fade, host);
            Storyboard.SetTargetProperty(fade, "Opacity");
            sb.Children.Add(fade);

            sb.Completed += (_, _) =>
            {
                if (chevron.Angle > 90) host.Height = double.NaN;
            };
        }
        else
        {
            double fromH = host.ActualHeight > 0 ? host.ActualHeight : 0;
            host.Height = fromH;
            var shrink = new DoubleAnimation { From = fromH, To = 0, Duration = duration, EasingFunction = ease, EnableDependentAnimation = true };
            Storyboard.SetTarget(shrink, host);
            Storyboard.SetTargetProperty(shrink, "Height");
            sb.Children.Add(shrink);

            var fade = new DoubleAnimation { From = host.Opacity, To = 0, Duration = duration, EasingFunction = ease };
            Storyboard.SetTarget(fade, host);
            Storyboard.SetTargetProperty(fade, "Opacity");
            sb.Children.Add(fade);

            sb.Completed += (_, _) =>
            {
                if (chevron.Angle < 90) host.Visibility = Visibility.Collapsed;
            };
        }
        sb.Begin();
    }
}
