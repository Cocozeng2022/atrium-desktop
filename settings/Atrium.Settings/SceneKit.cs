using Microsoft.UI;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;
using Windows.Foundation;
using Windows.UI;

namespace Atrium.Settings;

internal enum KitStyle
{
    Plain,
    Tinted,
    Accent,
    Raised,
    OnAccent,
}

internal sealed class PanelInk
{
    public static Color FromArgb(uint argb) => Color.FromArgb((byte)(argb >> 24), (byte)(argb >> 16), (byte)(argb >> 8), (byte)argb);
    public static Color WithAlpha(uint argb, double a) =>
        Color.FromArgb((byte)Math.Round(255 * Math.Clamp(a, 0, 1)), (byte)(argb >> 16), (byte)(argb >> 8), (byte)argb);

    public readonly SolidColorBrush Text = new(), Sub = new(), Faint = new(), Track = new(), Divider = new(),
        Hover = new(), Press = new(), Card = new(), CardHot = new(), Border = new(), Solid = new(),
        Accent = new(FromArgb(Design.ColorAccent)), AccentText = new(Colors.White), AccentSub = new(Color.FromArgb(204, 255, 255, 255)),
        Red = new(), Orange = new(FromArgb(Design.ColorOrange)), Green = new(FromArgb(Design.ColorGreen)), Pink = new(FromArgb(Design.ColorPink)),
        Level = new(), LevelEdge = new(), LevelMuted = new(WithAlpha(Design.ColorLevelFill, 0.6)),
        OnFill = new(WithAlpha(Design.ColorLevelIcon, 0.94)),
        RaisedFace = new(Color.FromArgb(247, 255, 255, 255)), RaisedInk = new(WithAlpha(Design.ColorInk.Light, 0.90)),
        OnAccentFace = new(Color.FromArgb(46, 255, 255, 255)),
        DropFill = new(WithAlpha(Design.ColorAccent, 0.24)),
        ScrollThumb = new();
    public bool? Dark;

    public static Color A(Color c, double a) => Color.FromArgb((byte)Math.Round(c.A * Math.Clamp(a, 0, 1)), c.R, c.G, c.B);

    public void Set(bool dark)
    {
        if (Dark == dark)
        {
            return;
        }
        Dark = dark;
        var ink = FromArgb(dark ? Design.ColorInk.Light : Design.ColorInk.Dark);
        var wash = dark ? Colors.Black : Colors.White;
        double Pick((double Light, double Dark) a) => dark ? a.Dark : a.Light;
        Text.Color = A(ink, Pick(Design.InkText));
        Sub.Color = A(ink, Pick(Design.InkSubtext));
        Faint.Color = A(ink, Pick(Design.InkFaint));
        Track.Color = A(ink, Pick(Design.InkTrack));
        Divider.Color = A(wash, Pick(Design.InkDivider));
        Hover.Color = A(wash, Pick(Design.InkHover));
        Press.Color = A(wash, Pick(Design.InkPress));
        Card.Color = A(wash, Pick(Design.InkCard));
        CardHot.Color = A(wash, Pick(Design.InkCardHot));
        Border.Color = A(wash, Pick(Design.InkBorder));
        Solid.Color = FromArgb(dark ? Design.ColorSolid.Light : Design.ColorSolid.Dark);
        Red.Color = FromArgb(dark ? Design.ColorRed.Light : Design.ColorRed.Dark);
        Level.Color = WithAlpha(Design.ColorLevelFill, dark ? 0.98 : 0.72);
        LevelEdge.Color = WithAlpha(Design.ColorLevelEdge, dark ? 0.17 : 0);
        ScrollThumb.Color = A(Sub.Color, 0.40);
    }
}

internal sealed partial class LevelBarView : Grid
{
    private readonly PanelInk _ink;
    private readonly Border _track, _fill;
    private readonly IconView _icon;
    private double _value;

    public LevelBarView(PanelInk ink, double value, Icon icon, bool enabled = true, bool muted = false)
    {
        _ink = ink;
        IsHitTestVisible = false;
        Height = Design.ControlSliderLevelBar;
        _track = new() { Background = ink.Track, IsHitTestVisible = false };
        _fill = new()
        {
            HorizontalAlignment = HorizontalAlignment.Left,
            BorderBrush = ink.LevelEdge,
            BorderThickness = new(0.75),
            IsHitTestVisible = false,
        };
        _icon = new()
        {
            Icon = icon,
            Size = IconSize.Sm,
            HorizontalAlignment = HorizontalAlignment.Left,
            VerticalAlignment = VerticalAlignment.Center,
            IsHitTestVisible = false,
        };
        Children.Add(_track);
        Children.Add(_fill);
        Children.Add(_icon);
        SizeChanged += (_, _) => Sync();
        Set(value, icon, enabled, muted);
    }

    public void Set(double value, Icon? icon = null, bool enabled = true, bool muted = false)
    {
        _value = Math.Clamp(value, 0, 1);
        if (icon is Icon next && _icon.Icon != next)
        {
            _icon.Icon = next;
        }
        _fill.Visibility = enabled ? Visibility.Visible : Visibility.Collapsed;
        _fill.Background = muted ? _ink.LevelMuted : _ink.Level;
        var brush = enabled ? _ink.OnFill : _ink.Faint;
        if (_icon.Foreground != brush)
        {
            _icon.Foreground = brush;
        }
        Sync();
    }

    private void Sync()
    {
        double w = ActualWidth > 0 ? ActualWidth : double.IsNaN(Width) ? 0 : Width;
        double h = ActualHeight > 0 ? ActualHeight : double.IsNaN(Height) ? Design.ControlSliderLevelBar : Height;
        if (w <= 0)
        {
            return;
        }
        _track.CornerRadius = new(h / 2);
        _fill.CornerRadius = new(h / 2);
        _fill.Width = h + Math.Max(0, w - h) * _value;
        _fill.Height = h;
        _icon.Width = h;
        _icon.Height = h;
    }
}

internal sealed partial class ScrubberView : Grid
{
    private readonly PanelInk _ink;
    private readonly Border _track, _fill;
    private readonly Ellipse _knob;
    private double _value;
    private bool _seekable = true, _hovered;

    public ScrubberView(PanelInk ink, double value, bool seekable = true, bool hovered = false, Brush? fill = null)
    {
        _ink = ink;
        IsHitTestVisible = false;
        Height = Design.ControlSliderScrubberKnob;
        _track = new()
        {
            Background = ink.Track,
            VerticalAlignment = VerticalAlignment.Center,
            IsHitTestVisible = false,
        };
        _fill = new()
        {
            HorizontalAlignment = HorizontalAlignment.Left,
            VerticalAlignment = VerticalAlignment.Center,
            IsHitTestVisible = false,
        };
        _knob = new()
        {
            Width = Design.ControlSliderScrubberKnob,
            Height = Design.ControlSliderScrubberKnob,
            HorizontalAlignment = HorizontalAlignment.Left,
            VerticalAlignment = VerticalAlignment.Center,
            IsHitTestVisible = false,
        };
        Children.Add(_track);
        Children.Add(_fill);
        Children.Add(_knob);
        SizeChanged += (_, _) => Sync();
        Set(value, seekable, hovered, fill);
    }

    public void Set(double value, bool seekable = true, bool hovered = false, Brush? fill = null)
    {
        _value = Math.Clamp(value, 0, 1);
        _seekable = seekable;
        _hovered = hovered;
        var brush = fill ?? _ink.Text;
        _fill.Background = brush;
        _knob.Fill = brush;
        _fill.Visibility = seekable ? Visibility.Visible : Visibility.Collapsed;
        _knob.Visibility = seekable && hovered ? Visibility.Visible : Visibility.Collapsed;
        Sync();
    }

    private void Sync()
    {
        double w = ActualWidth > 0 ? ActualWidth : double.IsNaN(Width) ? 0 : Width;
        double h = _seekable && _hovered ? Design.ControlSliderScrubberHot : Design.ControlSliderTrack;
        _track.Height = h;
        _track.CornerRadius = new(h / 2);
        _fill.Height = h;
        _fill.CornerRadius = new(h / 2);
        if (w <= 0)
        {
            return;
        }
        double x = w * _value;
        _fill.Width = Math.Max(h, x);
        _knob.Margin = new(Math.Clamp(x - Design.ControlSliderScrubberKnob / 2, 0, Math.Max(0, w - Design.ControlSliderScrubberKnob)), 0, 0, 0);
    }
}

internal sealed partial class SliderView : Grid
{
    private readonly PanelInk _ink;
    private readonly bool _glass;
    private readonly Border _track, _fill;
    private readonly Ellipse _shadow, _knob;
    private double _value;

    public SliderView(PanelInk ink, double value, bool glass = true, bool muted = false, bool disabled = false)
    {
        _ink = ink;
        _glass = glass;
        IsHitTestVisible = false;
        Height = Design.ControlSliderKnob;
        _track = new()
        {
            Height = Design.ControlSliderTrack,
            CornerRadius = new(Design.ControlSliderTrack / 2),
            Background = ink.Track,
            VerticalAlignment = VerticalAlignment.Center,
            IsHitTestVisible = false,
        };
        _fill = new()
        {
            Height = Design.ControlSliderTrack,
            CornerRadius = new(Design.ControlSliderTrack / 2),
            HorizontalAlignment = HorizontalAlignment.Left,
            VerticalAlignment = VerticalAlignment.Center,
            IsHitTestVisible = false,
        };
        _shadow = new()
        {
            Width = Design.ControlSliderKnob + 1,
            Height = Design.ControlSliderKnob + 1,
            Fill = SceneKit.RaisedShadowBrush,
            HorizontalAlignment = HorizontalAlignment.Left,
            VerticalAlignment = VerticalAlignment.Center,
            IsHitTestVisible = false,
        };
        _knob = new()
        {
            Width = Design.ControlSliderKnob,
            Height = Design.ControlSliderKnob,
            Fill = SceneKit.KnobBrush,
            HorizontalAlignment = HorizontalAlignment.Left,
            VerticalAlignment = VerticalAlignment.Center,
            IsHitTestVisible = false,
        };
        Children.Add(_track);
        Children.Add(_fill);
        Children.Add(_shadow);
        Children.Add(_knob);
        SizeChanged += (_, _) => Sync();
        Set(value, muted, disabled);
    }

    public void Set(double value, bool muted = false, bool disabled = false)
    {
        _value = Math.Clamp(value, 0, 1);
        _fill.Background = disabled || muted ? _ink.Faint : _glass ? _ink.Text : _ink.Accent;
        _shadow.Visibility = _knob.Visibility = disabled ? Visibility.Collapsed : Visibility.Visible;
        Sync();
    }

    private void Sync()
    {
        double w = ActualWidth > 0 ? ActualWidth : double.IsNaN(Width) ? 0 : Width;
        if (w <= 0)
        {
            return;
        }
        const double KnobR = Design.ControlSliderKnob / 2;
        double x = KnobR + Math.Max(0, w - Design.ControlSliderKnob) * _value;
        _fill.Width = Math.Max(Design.ControlSliderTrack, x);
        _shadow.Margin = new(x - KnobR - 0.5, 1.2, 0, 0);
        _knob.Margin = new(x - KnobR, 0, 0, 0);
    }
}

internal sealed partial class PageDotsView : StackPanel
{
    private readonly PanelInk _ink;
    private readonly Ellipse[] _dots;

    public PageDotsView(PanelInk ink, int pages, int current = 0)
    {
        _ink = ink;
        Orientation = Orientation.Horizontal;
        Spacing = Design.ControlDotsStep - Design.ControlDotsSize;
        HorizontalAlignment = HorizontalAlignment.Center;
        VerticalAlignment = VerticalAlignment.Center;
        IsHitTestVisible = false;
        Height = Design.ControlDotsSize;
        Width = SceneKit.PageDotsWidth(pages);
        _dots = new Ellipse[Math.Max(0, pages)];
        for (int i = 0; i < _dots.Length; i++)
        {
            var dot = new Ellipse
            {
                Width = Design.ControlDotsSize,
                Height = Design.ControlDotsSize,
                IsHitTestVisible = false,
            };
            _dots[i] = dot;
            Children.Add(dot);
        }
        Set(current);
    }

    public void Set(int current)
    {
        for (int i = 0; i < _dots.Length; i++)
        {
            _dots[i].Fill = i == current ? _ink.Text : _ink.Track;
        }
    }
}

internal static class SceneKit
{
    private static readonly SolidColorBrush TransparentBrush = new(Colors.Transparent);
    internal static readonly SolidColorBrush RaisedShadowBrush = new(Color.FromArgb(41, 0, 0, 0));
    private static readonly SolidColorBrush RaisedHoverBrush = new(Color.FromArgb(247, 237, 237, 237));
    private static readonly SolidColorBrush RaisedPressBrush = new(Color.FromArgb(247, 214, 214, 214));
    private static readonly SolidColorBrush OnAccentHoverBrush = new(Color.FromArgb(82, 255, 255, 255));
    internal static readonly SolidColorBrush KnobBrush = new(Color.FromArgb(250, 255, 255, 255));
    private static readonly SolidColorBrush SwitchShadowBrush = new(Color.FromArgb(31, 0, 0, 0));
    private static readonly Dictionary<(string, double, bool), double> TextWidths = [];

    private static TextBlock Label(string text, double size, Brush brush, bool bold = false, TextAlignment align = TextAlignment.Left) => new()
    {
        Text = text,
        FontSize = size,
        Foreground = brush,
        TextAlignment = align,
        IsTextScaleFactorEnabled = false,
        IsHitTestVisible = false,
        TextWrapping = TextWrapping.NoWrap,
        TextTrimming = TextTrimming.CharacterEllipsis,
        MaxLines = 1,
        VerticalAlignment = VerticalAlignment.Center,
        FontFamily = (FontFamily)Application.Current.Resources[bold ? "TitleFont" : "TextFont"],
    };

    private static IconSize IconFor(double diameter) => diameter >= Design.ControlIconButtonLarge ? IconSize.Md : IconSize.Sm;

    private static SolidColorBrush Face(PanelInk ink, KitStyle style, bool hovered, bool pressed, bool selected, bool disabled)
    {
        if (disabled)
        {
            return style == KitStyle.Tinted ? ink.Card : TransparentBrush;
        }
        if (style == KitStyle.Accent || selected)
        {
            return ink.Accent;
        }
        return style switch
        {
            KitStyle.Tinted => pressed ? ink.Press : hovered ? ink.CardHot : ink.Card,
            KitStyle.Raised => pressed ? RaisedPressBrush : hovered ? RaisedHoverBrush : ink.RaisedFace,
            KitStyle.OnAccent => hovered || pressed ? OnAccentHoverBrush : ink.OnAccentFace,
            _ => pressed ? ink.Press : hovered ? ink.Hover : TransparentBrush,
        };
    }

    private static Brush Ink(PanelInk ink, KitStyle style, Brush normal, bool selected, bool disabled)
    {
        if (disabled)
        {
            return ink.Faint;
        }
        if (style is KitStyle.Accent or KitStyle.OnAccent || selected)
        {
            return ink.AccentText;
        }
        return style == KitStyle.Raised ? ink.RaisedInk : normal;
    }

    public static double TextWidth(string text, double size, bool bold = false)
    {
        if (TextWidths.TryGetValue((text, size, bold), out double w))
        {
            return w;
        }
        var t = Label(text, size, TransparentBrush, bold);
        t.Measure(new Size(double.PositiveInfinity, double.PositiveInfinity));
        return TextWidths[(text, size, bold)] = t.DesiredSize.Width;
    }

    public static double ButtonWidth(string label, Icon? icon = null, bool compact = false, KitStyle style = KitStyle.Tinted)
    {
        double pad = style == KitStyle.Accent ? Design.ControlButtonPadXAccent : compact ? Design.ControlButtonPadXSmall : Design.ControlButtonPadX;
        double iconW = icon is not null ? Design.IconSmBox + (label.Length == 0 ? 0 : Design.ControlButtonIconGap) : 0;
        return 2 * pad + iconW + TextWidth(label, compact ? Design.TypeFootnote : Design.TypeBody);
    }

    public static double ChipWidth(string label, Icon? icon = null, bool compact = false)
    {
        double h = compact ? Design.ControlButtonHeightSmall : Design.ControlChipHeight;
        double pad = compact ? Design.ControlButtonPadXSmall : Design.ControlChipPadX;
        double size = compact ? Design.TypeFootnote : Design.TypeBody;
        if (label.Length == 0)
        {
            return h;
        }
        double iconW = icon is not null ? Design.IconSmBox + Design.ControlButtonIconGap : 0;
        return 2 * pad + iconW + TextWidth(label, size, bold: true);
    }

    public static double PageDotsWidth(int pages) => pages <= 0 ? 0 : (pages - 1) * Design.ControlDotsStep + Design.ControlDotsSize;

    public static FrameworkElement Field(PanelInk ink, string text = "", string placeholder = "", bool large = false, bool search = true,
        bool centred = false, bool focused = false, bool caret = false, bool hovered = false, bool clear = false, double? height = null)
    {
        double h = height ?? (large ? Design.ControlFieldHeightLarge : Design.ControlFieldHeight);
        double size = large ? Design.TypeTitle : Design.TypeBody;
        double line = large ? Design.TypeTitleLine : Design.TypeBodyLine;
        double box = large ? Design.IconMdBox : Design.IconSmBox;
        double inset = large ? Design.ControlFieldIconInsetLarge : Design.ControlFieldIconInset;
        double textGap = large ? Design.ControlFieldTextGapLarge : Design.ControlFieldTextGap;

        var grid = new Grid { IsHitTestVisible = false };
        if (search)
        {
            grid.Children.Add(new IconView
            {
                Icon = Icon.Search,
                Size = large ? IconSize.Md : IconSize.Sm,
                Foreground = ink.Sub,
                Width = box,
                HorizontalAlignment = HorizontalAlignment.Left,
                VerticalAlignment = VerticalAlignment.Center,
                Margin = new(inset, 0, 0, 0),
                IsHitTestVisible = false,
            });
        }

        bool showClear = search && clear && text.Length > 0;
        double rightPad = showClear ? Design.SpaceS + Design.ControlIconButtonSmall + Design.SpaceXs : inset;
        if (showClear)
        {
            var clearBtn = IconButton(ink, Icon.X, Design.ControlIconButtonSmall, KitStyle.Plain);
            clearBtn.HorizontalAlignment = HorizontalAlignment.Right;
            clearBtn.VerticalAlignment = VerticalAlignment.Center;
            clearBtn.Margin = new(0, 0, Design.SpaceS, 0);
            grid.Children.Add(clearBtn);
        }

        double leftPad = search ? inset + box + textGap : inset;
        bool hasText = text.Length > 0;
        var textRow = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            VerticalAlignment = VerticalAlignment.Center,
            HorizontalAlignment = centred ? HorizontalAlignment.Center : HorizontalAlignment.Left,
            Margin = new(leftPad, 0, rightPad, 0),
            IsHitTestVisible = false,
        };
        var caretBar = new Border
        {
            Width = Design.ControlFieldCaret,
            Height = line,
            CornerRadius = new(Design.ControlFieldCaret / 2),
            Background = ink.Accent,
            VerticalAlignment = VerticalAlignment.Center,
            IsHitTestVisible = false,
        };
        if (focused && caret && !hasText)
        {
            caretBar.Margin = new(0, 0, -Design.ControlFieldCaret, 0);
            textRow.Children.Add(caretBar);
        }
        textRow.Children.Add(Label(hasText ? text : placeholder, size, hasText ? ink.Text : ink.Faint, false,
            centred ? TextAlignment.Center : TextAlignment.Left));
        if (focused && caret && hasText)
        {
            textRow.Children.Add(caretBar);
        }
        grid.Children.Add(textRow);

        return new Border
        {
            Height = h,
            CornerRadius = new(large ? 0 : h / 2),
            Background = large ? TransparentBrush : hovered ? ink.CardHot : ink.Card,
            BorderBrush = large ? TransparentBrush : focused ? ink.Accent : ink.Border,
            BorderThickness = new(large ? 0 : focused ? Design.ControlFieldFocusStroke : 1),
            IsHitTestVisible = false,
            Child = grid,
        };
    }

    public static PageDotsView PageDots(PanelInk ink, int pages, int current = 0) => new(ink, pages, current);

    public static FrameworkElement Chip(PanelInk ink, string label, Icon? icon = null, bool selected = false, bool hovered = false,
        bool pressed = false, bool disabled = false, bool compact = false)
    {
        double h = compact ? Design.ControlButtonHeightSmall : Design.ControlChipHeight;
        double pad = compact ? Design.ControlButtonPadXSmall : Design.ControlChipPadX;
        double size = compact ? Design.TypeFootnote : Design.TypeBody;
        var foreground = disabled ? ink.Faint : selected ? ink.AccentText : hovered ? ink.Text : ink.Sub;
        var content = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            Spacing = Design.ControlButtonIconGap,
            Padding = label.Length > 0 ? new(pad, 0, pad, 0) : default,
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
            IsHitTestVisible = false,
        };
        if (icon is Icon glyph)
        {
            content.Children.Add(new IconView
            {
                Icon = glyph,
                Size = IconSize.Sm,
                Foreground = foreground,
                Width = Design.IconSmBox,
                IsHitTestVisible = false,
            });
        }
        if (label.Length > 0)
        {
            content.Children.Add(Label(label, size, foreground, selected));
        }
        return new Border
        {
            Height = h,
            CornerRadius = new(h / 2),
            Background = Face(ink, KitStyle.Plain, hovered, pressed, selected, disabled),
            IsHitTestVisible = false,
            Child = content,
        };
    }

    public static FrameworkElement Button(PanelInk ink, string label, Icon? icon = null, KitStyle style = KitStyle.Tinted, bool compact = false,
        bool hovered = false, bool pressed = false, bool selected = false, bool disabled = false)
    {
        double h = compact ? Design.ControlButtonHeightSmall : Design.ControlButtonHeight;
        double size = compact ? Design.TypeFootnote : Design.TypeBody;
        var foreground = Ink(ink, style, ink.Text, selected, disabled);
        var content = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            Spacing = Design.ControlButtonIconGap,
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
            IsHitTestVisible = false,
        };
        if (icon is Icon glyph)
        {
            content.Children.Add(new IconView
            {
                Icon = glyph,
                Size = IconSize.Sm,
                Foreground = foreground,
                Width = Design.IconSmBox,
                IsHitTestVisible = false,
            });
        }
        if (label.Length > 0)
        {
            content.Children.Add(Label(label, size, foreground));
        }
        return new Border
        {
            Height = h,
            CornerRadius = new(h / 2),
            Background = Face(ink, style, hovered, pressed, selected, disabled),
            IsHitTestVisible = false,
            Child = content,
        };
    }

    public static FrameworkElement IconButton(PanelInk ink, Icon icon, double diameter = Design.ControlIconButtonStandard,
        KitStyle style = KitStyle.Plain, bool hovered = false, bool pressed = false, bool selected = false, bool disabled = false)
    {
        var grid = new Grid { Width = diameter, Height = diameter, IsHitTestVisible = false };
        if (style == KitStyle.Raised && !disabled)
        {
            grid.Children.Add(new Ellipse
            {
                Width = diameter + 3,
                Height = diameter + 3,
                Fill = RaisedShadowBrush,
                Margin = new(-1.5, -0.5, -1.5, -2.5),
                IsHitTestVisible = false,
            });
        }
        grid.Children.Add(new Border
        {
            CornerRadius = new(diameter / 2),
            Background = Face(ink, style, hovered, pressed, selected, disabled),
            IsHitTestVisible = false,
        });
        var glyph = new IconView
        {
            Icon = icon,
            Size = IconFor(diameter),
            Foreground = Ink(ink, style, ink.Text, selected, disabled),
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
            IsHitTestVisible = false,
        };
        if (pressed)
        {
            glyph.RenderTransformOrigin = new(0.5, 0.5);
            glyph.RenderTransform = new ScaleTransform { ScaleX = Design.ControlIconButtonPressScale, ScaleY = Design.ControlIconButtonPressScale };
        }
        grid.Children.Add(glyph);
        return grid;
    }

    public static FrameworkElement Switch(PanelInk ink, bool on, bool hovered = false, bool disabled = false)
    {
        const double W = Design.ControlSwitchWidth, H = Design.ControlSwitchHeight, Knob = Design.ControlSwitchKnob, Inset = Design.ControlSwitchInset;
        var grid = new Grid { Width = W, Height = H, Opacity = disabled ? 0.5 : 1, IsHitTestVisible = false };
        grid.Children.Add(new Border
        {
            CornerRadius = new(H / 2),
            Background = on ? ink.Accent : hovered ? ink.Hover : ink.Track,
            IsHitTestVisible = false,
        });
        var align = on ? HorizontalAlignment.Right : HorizontalAlignment.Left;
        grid.Children.Add(new Ellipse
        {
            Width = Knob,
            Height = Knob,
            Fill = SwitchShadowBrush,
            HorizontalAlignment = align,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new(Inset, 1, Inset, 0),
            IsHitTestVisible = false,
        });
        grid.Children.Add(new Ellipse
        {
            Width = Knob - 1,
            Height = Knob - 1,
            Fill = KnobBrush,
            HorizontalAlignment = align,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new(Inset + 0.5, 0, Inset + 0.5, 0),
            IsHitTestVisible = false,
        });
        return grid;
    }

    public static SliderView Slider(PanelInk ink, double value, bool glass = true, bool muted = false, bool disabled = false) =>
        new(ink, value, glass, muted, disabled);

    public static ScrubberView Scrubber(PanelInk ink, double value, bool seekable = true, bool hovered = false, Brush? fill = null) =>
        new(ink, value, seekable, hovered, fill);

    public static LevelBarView LevelBar(PanelInk ink, double value, Icon icon, bool enabled = true, bool muted = false) =>
        new(ink, value, icon, enabled, muted);

    // `detail` follows the title on its line after a dash (where a result is), in the secondary ink.
    public static FrameworkElement Row(PanelInk ink, double radius, string title, string? subtitle = null, Icon? icon = null,
        FrameworkElement? lead = null, FrameworkElement? trail = null, bool selected = false, bool hovered = false, bool pressed = false,
        bool disabled = false, string? detail = null)
    {
        var grid = new Grid { IsHitTestVisible = false };
        grid.Children.Add(new Border
        {
            CornerRadius = new(radius),
            Background = selected && !disabled
                ? Face(ink, KitStyle.Accent, hovered, pressed, true, false)
                : Face(ink, KitStyle.Plain, hovered, pressed, false, disabled),
            IsHitTestVisible = false,
        });
        var foreground = disabled ? ink.Faint : selected ? ink.AccentText : ink.Text;
        var secondary = disabled ? ink.Faint : selected ? ink.AccentSub : ink.Sub;
        var leadSlot = new Grid
        {
            Width = Design.ControlRowLead,
            HorizontalAlignment = HorizontalAlignment.Left,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new(Design.SpaceXs, 0, 0, 0),
            IsHitTestVisible = false,
        };
        if (lead is not null)
        {
            leadSlot.Children.Add(lead);
        }
        else if (icon is Icon glyph)
        {
            leadSlot.Children.Add(new IconView
            {
                Icon = glyph,
                Size = IconSize.Lg,
                Foreground = foreground,
                IsHitTestVisible = false,
            });
        }
        grid.Children.Add(leadSlot);

        double textLeft = Design.SpaceXs + Design.ControlRowLead + Design.ControlRowTextGap;
        double textRight = Design.ControlRowTrailInset;
        if (trail is not null)
        {
            trail.HorizontalAlignment = HorizontalAlignment.Right;
            trail.VerticalAlignment = VerticalAlignment.Center;
            trail.Margin = new(0, 0, Design.ControlRowTrailInset, 0);
            grid.Children.Add(trail);
            textRight += (double.IsNaN(trail.Width) ? Design.ControlIconButtonSmall : trail.Width) + Design.SpaceS;
        }

        if (subtitle is null)
        {
            var titleBlock = Label(title, Design.TypeBody, foreground);
            if (detail is not null)
            {
                titleBlock.Inlines.Add(new Microsoft.UI.Xaml.Documents.Run { Text = "  \u2014 " + detail, Foreground = secondary });
            }
            titleBlock.Margin = new(textLeft, 0, textRight, 0);
            grid.Children.Add(titleBlock);
        }
        else
        {
            var stack = new StackPanel
            {
                VerticalAlignment = VerticalAlignment.Center,
                Margin = new(textLeft, 0, textRight, 0),
                IsHitTestVisible = false,
            };
            stack.Children.Add(Label(title, Design.TypeBody, foreground, bold: true));
            stack.Children.Add(Label(subtitle, Design.TypeFootnote, secondary));
            grid.Children.Add(stack);
        }
        return grid;
    }

    public static TextBlock SectionHeader(PanelInk ink, string text) => Label(text, Design.TypeFootnote, ink.Sub, bold: true);

    public static FrameworkElement Checkbox(PanelInk ink, bool isChecked, bool hovered = false, bool pressed = false)
    {
        // A circle (an ellipse, not a rounded border: the continuous corners would make it a squircle).
        const double Size = Design.ControlCheckboxSize;
        var box = new Grid { Width = Size, Height = Size, IsHitTestVisible = false };
        if (isChecked)
        {
            box.Children.Add(new Ellipse { Fill = Face(ink, KitStyle.Accent, hovered, pressed, true, false) });
            box.Children.Add(new IconView { Icon = Icon.Check, Size = IconSize.Xs, Foreground = ink.AccentText });
        }
        else
        {
            box.Children.Add(new Ellipse { Fill = Face(ink, KitStyle.Tinted, hovered, pressed, false, false), Stroke = ink.Faint, StrokeThickness = 1 });
        }
        return box;
    }

    public static Border FocusRing(PanelInk ink, double radius, double shown = 1)
    {
        const double W = Design.ControlFieldFocusStroke, Out = W / 2 + 1;
        return new()
        {
            CornerRadius = new(radius + Out),
            BorderBrush = ink.Accent,
            BorderThickness = new(W),
            Margin = new(-Out),
            Opacity = shown,
            IsHitTestVisible = false,
        };
    }

    public static Border DropTarget(PanelInk ink, double radius, double shown = 1) => new()
    {
        CornerRadius = new(radius),
        Background = ink.DropFill,
        BorderBrush = ink.Accent,
        BorderThickness = new(Design.ControlFieldFocusStroke),
        Opacity = shown,
        IsHitTestVisible = false,
    };

    public static Border Scrollbar(PanelInk ink, bool hovered = false, bool dragging = false, double shown = 1)
    {
        double w = hovered || dragging ? Design.ControlScrollbarWidthHot : Design.ControlScrollbarWidth;
        return new()
        {
            Width = w,
            CornerRadius = new(w / 2),
            Background = dragging ? ink.Sub : ink.ScrollThumb,
            Opacity = dragging ? 0.56 * shown : shown,
            IsHitTestVisible = false,
        };
    }

    public static Border IconPlaceholder(PanelInk ink, double size, Icon? icon = null, string? name = null)
    {
        UIElement? inner = null;
        if (icon is Icon glyph)
        {
            inner = new IconView
            {
                Icon = glyph,
                Size = size >= 48 ? IconSize.Lg : size >= 32 ? IconSize.Md : IconSize.Sm,
                Foreground = ink.Faint,
                HorizontalAlignment = HorizontalAlignment.Center,
                VerticalAlignment = VerticalAlignment.Center,
                IsHitTestVisible = false,
            };
        }
        else if (!string.IsNullOrEmpty(name))
        {
            inner = Label(name[..1], Math.Max(Design.TypeCaption, size * 0.45), ink.Faint, bold: true, align: TextAlignment.Center);
        }
        return new()
        {
            Width = size,
            Height = size,
            CornerRadius = new(size * 0.22),
            Background = ink.CardHot,
            IsHitTestVisible = false,
            Child = inner,
        };
    }

    public static FrameworkElement AddTile(PanelInk ink, double width, double height, double radius, bool hovered = false)
    {
        var grid = new Grid { Width = width, Height = height, IsHitTestVisible = false };
        if (hovered)
        {
            grid.Children.Add(new Border { CornerRadius = new(radius), Background = ink.CardHot, IsHitTestVisible = false });
        }
        grid.Children.Add(new Rectangle
        {
            Width = width,
            Height = height,
            RadiusX = radius,
            RadiusY = radius,
            Stroke = ink.Border,
            StrokeThickness = 1,
            StrokeDashArray = [4, 3],
            IsHitTestVisible = false,
        });
        grid.Children.Add(new IconView
        {
            Icon = Icon.Plus,
            Size = Math.Min(width, height) >= 48 ? IconSize.Lg : IconSize.Md,
            Foreground = ink.Sub,
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
            IsHitTestVisible = false,
        });
        return grid;
    }

    public static Border CountBadge(PanelInk ink, int count, bool accent = false, double height = Design.ControlBadgeHeight)
    {
        string text = count > (int)Design.ControlBadgeMax ? $"{(int)Design.ControlBadgeMax}+" : count.ToString();
        double pad = text.Length > 1 ? Design.ControlBadgePadX : 0;
        return new()
        {
            MinWidth = height,
            Height = height,
            Padding = new(pad, 0, pad, 0),
            CornerRadius = new(height / 2),
            Background = accent ? ink.Accent : ink.Red,
            IsHitTestVisible = false,
            Child = Label(text, height * Design.TypeCaption / Design.ControlBadgeHeight, ink.AccentText, bold: true, align: TextAlignment.Center),
        };
    }

    public static Ellipse DotBadge(PanelInk ink, bool accent = false) => new()
    {
        Width = Design.ControlBadgeDot,
        Height = Design.ControlBadgeDot,
        Fill = accent ? ink.Accent : ink.Red,
        IsHitTestVisible = false,
    };

    public static Border Avatar(PanelInk ink, string initial, double size = Design.ControlAvatarStandard) => new()
    {
        Width = size,
        Height = size,
        CornerRadius = new(size / 2),
        Background = ink.Accent,
        IsHitTestVisible = false,
        Child = Label(initial, size * 0.45, ink.AccentText, bold: true, align: TextAlignment.Center),
    };

    public static Border Tag(PanelInk ink, string text, bool accent = false) => new()
    {
        Height = Design.ControlTagHeight,
        Padding = new(Design.ControlTagPadX, 0, Design.ControlTagPadX, 0),
        CornerRadius = new(Design.ControlTagHeight / 2),
        Background = accent ? ink.Accent : ink.Card,
        IsHitTestVisible = false,
        Child = Label(text, Design.TypeCaption, accent ? ink.AccentText : ink.Sub, bold: true, align: TextAlignment.Center),
    };

    public static Border Tooltip(PanelInk ink, string text) => new()
    {
        MinHeight = Design.ControlTooltipHeight,
        Padding = new(Design.ControlTooltipPadX, 3, Design.ControlTooltipPadX, 4),
        CornerRadius = new(Design.RadiusM),
        Background = ink.Solid,
        BorderBrush = ink.Border,
        BorderThickness = new(1),
        IsHitTestVisible = false,
        Child = Label(text, Design.TypeFootnote, ink.Text),
    };

    public static StackPanel EmptyState(PanelInk ink, string title, string? note = null, Icon? icon = null)
    {
        var stack = new StackPanel
        {
            Spacing = Design.ControlEmptyGap,
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
            IsHitTestVisible = false,
        };
        if (icon is Icon glyph)
        {
            stack.Children.Add(new IconView
            {
                Icon = glyph,
                Size = IconSize.Xl,
                Foreground = ink.Faint,
                HorizontalAlignment = HorizontalAlignment.Center,
                IsHitTestVisible = false,
            });
        }
        stack.Children.Add(Label(title, Design.TypeBody, ink.Sub, bold: true, align: TextAlignment.Center));
        if (!string.IsNullOrEmpty(note))
        {
            stack.Children.Add(Label(note, Design.TypeFootnote, ink.Faint, align: TextAlignment.Center));
        }
        return stack;
    }
}
