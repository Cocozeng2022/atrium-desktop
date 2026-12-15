using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;
using Windows.Foundation;
using Windows.UI;
using Path = Microsoft.UI.Xaml.Shapes.Path;

namespace Atrium.Settings;

// The battery symbol as the core draws it (native/core/render/battery_glyph.h): a plump rounded body in a
// firm half-strong outline, a small round terminal, the charge solid inside, a bolt cut out of it while
// charging. Width w, height w / Aspect, its top left where it is placed.
internal sealed partial class BatteryGlyph : Canvas
{
    public const double Aspect = 1.8;
    private readonly Path _body = new() { IsHitTestVisible = false }, _nub = new() { IsHitTestVisible = false }, _fill = new() { IsHitTestVisible = false };
    private readonly SolidColorBrush _outline = new(), _ink = new();

    public BatteryGlyph()
    {
        IsHitTestVisible = false;
        _body.Stroke = _nub.Fill = _outline;
        _fill.Fill = _ink;
        Children.Add(_body);
        Children.Add(_nub);
        Children.Add(_fill);
    }

    public void Update(double w, Color ink, int percent, bool charging)
    {
        double gap = w * 0.025, nubW = w * 0.06, bodyW = w - gap - nubW, bodyH = w / Aspect, cy = bodyH / 2;
        double rad = bodyH * 0.3, line = Math.Max(0.75, bodyH * 0.12);
        Width = w;
        Height = bodyH;
        var body = new Rect(line / 2, line / 2, bodyW - line, bodyH - line);
        _outline.Color = StatusGlyph.Fade(ink, 0.55);
        _ink.Color = ink;
        _body.Data = StatusIcons.RoundRect(body, rad);
        _body.StrokeThickness = line;
        _nub.Data = StatusIcons.RoundRect(new Rect(bodyW + gap, cy - bodyH * 0.18, nubW, bodyH * 0.36), nubW);
        double pad = line / 2 + Math.Max(0.75, bodyH * 0.1), level = Math.Clamp(percent / 100.0, 0, 1);
        var inner = new Rect(body.Left + pad, body.Top + pad, Math.Max(0, body.Width - 2 * pad), Math.Max(0, body.Height - 2 * pad));
        var shape = new GeometryGroup { FillRule = FillRule.EvenOdd };
        if (level > 0) shape.Children.Add(StatusIcons.RoundRect(new Rect(inner.Left, inner.Top, inner.Width * level, inner.Height), Math.Max(0, rad - pad)));
        if (charging)
        {
            double bx = (body.Left + body.Right) / 2, k = bodyH * 0.78;
            var bolt = new PathFigure { IsClosed = true, IsFilled = true, StartPoint = Bolt(0) };
            for (int i = 1; i < StatusGlyph.BatteryBoltPoints.Length; i++) bolt.Segments.Add(new LineSegment { Point = Bolt(i) });
            shape.Children.Add(new PathGeometry { Figures = { bolt } });
            Point Bolt(int i) => new(bx + StatusGlyph.BatteryBoltPoints[i].X * k, cy + StatusGlyph.BatteryBoltPoints[i].Y * k);
        }
        _fill.Data = shape;
    }
}

// The control centre's symbol as the menu bar draws it (MenuBar::PaintEntry): two switches, light
// outlines, the upper's knob at its left and the lower's at its right; `size` wide.
internal sealed partial class ControlGlyph : Canvas
{
    // The control centre's two switches (MenuBar::PaintEntry): hollow, so 14 x 12 in the live area; two outlined
    // capsules 5.5 tall a 1 DIP gap apart, each with a filled knob inside one end, the upper left, the lower right.
    public ControlGlyph(Color ink)
    {
        IsHitTestVisible = false;
        double s = Design.IconSmStroke, pill = (Design.IconSmSquare - 1) / 2;
        Width = Design.IconSmLive;
        Height = Design.IconSmSquare;
        var brush = new SolidColorBrush(ink);
        foreach (bool upper in new[] { true, false })
        {
            double top = upper ? 0 : Height - pill;
            var capsule = new Rectangle { Width = Width, Height = pill, RadiusX = pill / 2, RadiusY = pill / 2, Stroke = brush, StrokeThickness = s };
            SetTop(capsule, top);
            Children.Add(capsule);
            var knob = new Ellipse { Width = pill - s, Height = pill - s, Fill = brush }; // inside the outline, on its centre line
            SetLeft(knob, (upper ? 0 : Width - pill) + s / 2);
            SetTop(knob, top + s / 2);
            Children.Add(knob);
        }
    }
}

// The rate arrow as the core draws it (Canvas::Arrow): as tall as the capitals of textPx, Aspect as wide,
// stroked as the small icons are at Body and in proportion elsewhere.
internal static class ArrowGlyph
{
    public const double Aspect = 0.7;

    public static double Width(double textPx) => textPx * Design.FontCap * Aspect;

    public static Path Create(double textPx, bool down, Color ink)
    {
        double h = textPx * Design.FontCap, w = h * Aspect;
        double stroke = h * Design.IconSmStroke / (Design.TypeBody * Design.FontCap);
        double r = (h - stroke) / 2, side = (w - stroke) / 2;
        double cx = w / 2, cy = h / 2;
        double tip = down ? cy + r : cy - r, tail = down ? cy - r : cy + r, head = down ? tip - side : tip + side;
        var shaft = new PathFigure { StartPoint = new Point(cx, tail), IsClosed = false, IsFilled = false };
        shaft.Segments.Add(new LineSegment { Point = new Point(cx, tip) });
        var wings = new PathFigure { StartPoint = new Point(cx - side, head), IsClosed = false, IsFilled = false };
        wings.Segments.Add(new LineSegment { Point = new Point(cx, tip) });
        wings.Segments.Add(new LineSegment { Point = new Point(cx + side, head) });
        return new Path
        {
            Data = new PathGeometry { Figures = { shaft, wings } },
            Width = w,
            Height = h,
            IsHitTestVisible = false,
            Stroke = new SolidColorBrush(ink),
            StrokeThickness = stroke,
            StrokeStartLineCap = PenLineCap.Round,
            StrokeEndLineCap = PenLineCap.Round,
            StrokeLineJoin = PenLineJoin.Round,
        };
    }
}
