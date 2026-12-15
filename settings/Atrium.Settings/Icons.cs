using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Windows.Foundation;

namespace Atrium.Settings;

// The icon sizes (DESIGN.md §7): the live area an icon's content fills and its stroke, as the core's IconSize.
public enum IconSize
{
    Xs,
    Sm,
    Md,
    Lg,
    Xl,
}

// Atrium's icons (IconData, from assets/icons), drawn as the core draws them (render/icon.h): the paths' span
// on the 24 grid (3..21) and the stroke fill the size's live area, centred in a square of the grid.
internal static class Icons
{
    private const double GridMid = 12, GridSpan = 18;

    internal static (double Live, double Stroke) Metrics(IconSize size) => size switch
    {
        IconSize.Xs => (Design.IconXsLive, Design.IconXsStroke),
        IconSize.Sm => (Design.IconSmLive, Design.IconSmStroke),
        IconSize.Md => (Design.IconMdLive, Design.IconMdStroke),
        IconSize.Lg => (Design.IconLgLive, Design.IconLgStroke),
        _ => (Design.IconXlLive, Design.IconXlStroke),
    };

    internal static double Scale(IconSize size)
    {
        var (live, stroke) = Metrics(size);
        return (live - stroke) / GridSpan;
    }

    // A derived size (the taskbar's, which scales with the bar): `live` across, stroked in the small size's proportion.
    internal static (double Live, double Stroke) Derived(double live) => (live, live * Design.IconSmStroke / Design.IconSmLive);

    // The ink around the icon's centre (left, top, right, bottom), the stroke included, as the core's IconInk.
    internal static (double Left, double Top, double Right, double Bottom) Ink(Icon icon, IconSize size)
    {
        var (_, filled, b) = IconData.Shapes[(int)icon];
        double k = Scale(size), half = filled ? 0 : Metrics(size).Stroke / 2;
        return ((b[0] - GridMid) * k - half, (b[1] - GridMid) * k - half, (b[2] - GridMid) * k + half, (b[3] - GridMid) * k + half);
    }

    // The icon as a shape: a square of the scaled grid (24 × the scale), the icon centred in it.
    internal static Microsoft.UI.Xaml.Shapes.Path Create(Icon icon, IconSize size, Brush ink)
    {
        var (live, stroke) = Metrics(size);
        return Create(icon, live, stroke, ink);
    }

    internal static Microsoft.UI.Xaml.Shapes.Path Create(Icon icon, double live, double stroke, Brush ink)
    {
        double k = (live - stroke) / GridSpan;
        var (ops, filled, _) = IconData.Shapes[(int)icon];
        // No transform at scale 1 (the 24 box): XAML draws nothing for a geometry under an identity ScaleTransform.
        var geometry = new PathGeometry { Transform = k == 1 ? null : new ScaleTransform { ScaleX = k, ScaleY = k } };
        PathFigure? figure = null;
        for (int i = 0; i < ops.Length;)
        {
            switch ((int)ops[i++])
            {
                case 0:
                    figure = new PathFigure { StartPoint = new Point(ops[i], ops[i + 1]), IsFilled = filled };
                    geometry.Figures.Add(figure);
                    i += 2;
                    break;
                case 1:
                    figure!.Segments.Add(new LineSegment { Point = new Point(ops[i], ops[i + 1]) });
                    i += 2;
                    break;
                case 2:
                    figure!.Segments.Add(new BezierSegment
                    {
                        Point1 = new Point(ops[i], ops[i + 1]),
                        Point2 = new Point(ops[i + 2], ops[i + 3]),
                        Point3 = new Point(ops[i + 4], ops[i + 5]),
                    });
                    i += 6;
                    break;
                default:
                    figure!.IsClosed = true;
                    break;
            }
        }
        var path = new Microsoft.UI.Xaml.Shapes.Path
        {
            Data = geometry,
            Width = 24 * k,
            Height = 24 * k,
            IsHitTestVisible = false,
            StrokeStartLineCap = PenLineCap.Round,
            StrokeEndLineCap = PenLineCap.Round,
            StrokeLineJoin = PenLineJoin.Round,
        };
        if (filled)
        {
            path.Fill = ink;
        }
        else
        {
            path.Stroke = ink;
            path.StrokeThickness = stroke;
        }
        return path;
    }
}

// An icon in XAML, in the inherited foreground: <local:IconView Icon="Bluetooth" Size="Sm" />.
public sealed partial class IconView : UserControl
{
    public IconView()
    {
        IsTabStop = false;
        IsHitTestVisible = false;
        HorizontalContentAlignment = HorizontalAlignment.Center;
        VerticalContentAlignment = VerticalAlignment.Center;
        RegisterPropertyChangedCallback(ForegroundProperty, (_, _) => Build());
        Build();
    }

    public Icon Icon
    {
        get;
        set
        {
            field = value;
            Build();
        }
    }

    public IconSize Size
    {
        get;
        set
        {
            field = value;
            Build();
        }
    } = IconSize.Md;

    private void Build() => Content = Icons.Create(Icon, Size, Foreground);
}
