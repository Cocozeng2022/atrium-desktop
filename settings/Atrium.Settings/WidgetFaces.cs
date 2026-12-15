using System.Globalization;
using Microsoft.UI;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Documents;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;
using Windows.Foundation;
using Windows.UI;
using Path = Microsoft.UI.Xaml.Shapes.Path;

namespace Atrium.Settings;

// A widget's face as the core paints it (native/core/ui/widget_faces.cpp): in its material's ink, with
// macOS's few accents (orange second hand and notes, green / red battery, blue calendar), in widget
// DIP (small 160 x 160, medium 336 x 160, large 336 x 336). The glass itself is rendered under it.
internal static partial class WidgetFaces
{
    private const double Pad = Design.WidgetPad; // kPad
    public static readonly Color Red = PanelInk.FromArgb(Design.ColorRed.Dark), Orange = PanelInk.FromArgb(Design.ColorOrange),
                                 Green = PanelInk.FromArgb(Design.ColorGreen), Blue = PanelInk.FromArgb(Design.ColorAccent);
    private static readonly string[] WeekLong = ["Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"];
    private static readonly string[] WeekShort = ["Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"];
    private static readonly string[] Months =
    [
        "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December",
    ];

    // What the weather's symbols are drawn over (widget_faces.cpp, Ink).
    private enum Ink { Light, Dark, Mono }

    // GlassPal / DuskPal / PaperPal: the inks and the accents of a material.
    private sealed record Pal(Color Text, Color Sub, Color Faint, Color Face, Color Track, Color Halo, bool Dark,
                              Color Red, Color Orange, Color Green, Color Blue, Color OnAccent, Color NightFace, Ink Icon)
    {
        private static Color White(double a) => Color.FromArgb((byte)Math.Round(255 * a), 255, 255, 255);

        // The glass's inks (Theme::For) and macOS's dark-mode accents.
        public static Pal For(bool dark)
        {
            var ink = PanelInk.FromArgb(dark ? Design.ColorInk.Light : Design.ColorInk.Dark);
            Color A(double a) => Color.FromArgb((byte)Math.Round(255 * a), ink.R, ink.G, ink.B);
            double text = dark ? Design.InkText.Dark : Design.InkText.Light;
            return new Pal(A(text), A(dark ? Design.InkSubtext.Dark : Design.InkSubtext.Light), A(dark ? Design.InkFaint.Dark : Design.InkFaint.Light),
                           A(dark ? Design.InkCard.Dark : Design.InkCard.Light), A(dark ? Design.InkTrack.Dark : Design.InkTrack.Light),
                           PanelInk.WithAlpha(dark ? 0xFFFFFFFFu : 0xFF000000u, dark ? Design.InkHalo.Dark : Design.InkHalo.Light), dark,
                           PanelInk.FromArgb(dark ? Design.ColorRed.Light : Design.ColorRed.Dark), WidgetFaces.Orange, WidgetFaces.Green, WidgetFaces.Blue,
                           White(0.98), Color.FromArgb(107, 0, 0, 0),
                           dark ? Ink.Dark : Ink.Light);
        }

        // Dusk: white only, the accents too; a disc's ink is dark.
        public static Pal Dusk() =>
            new(White(Design.InkText.Light), White(0.72), White(0.50), White(0.12), White(0.22), Color.FromArgb(128, 0, 0, 0), false,
                White(Design.InkText.Light), White(Design.InkText.Light), White(Design.InkText.Light), White(Design.InkText.Light),
                PanelInk.WithAlpha(Design.SurfacePage.Dark, 0.92), Color.FromArgb(82, 0, 0, 0), Ink.Mono);

        // Color on a white face: dark ink, macOS's light-mode accents (DESIGN.md §16), no halo.
        public static Pal Paper()
        {
            static Color A(double a) => PanelInk.WithAlpha(Design.SurfaceInk.Light, a);
            return new Pal(A(0.94), A(0.58), A(0.36), A(0.05), A(0.10), Colors.Transparent, true,
                           Color.FromArgb(255, 0xFF, 0x3B, 0x30), Color.FromArgb(255, 0xFF, 0x95, 0x00), Color.FromArgb(255, 0x34, 0xC7, 0x59),
                           Color.FromArgb(255, 0x00, 0x7A, 0xFF), White(0.98), PanelInk.FromArgb(Design.SurfacePage.Dark), Ink.Dark);
        }

        // Color on the weather's sky: the light glass ink without its halo.
        public static Pal Sky() => For(false) with { Halo = Colors.Transparent };
    }

    public static (double W, double H) Size(string size) => size switch
    {
        "small" => (Design.WidgetCell, Design.WidgetCell),
        "large" => (2 * Design.WidgetCell + Design.WidgetGap, 2 * Design.WidgetCell + Design.WidgetGap),
        _ => (2 * Design.WidgetCell + Design.WidgetGap, Design.WidgetCell),
    };

    // material: glass (the glass's ink: darkInk), dusk (a dark veil, white only) or color (an opaque face).
    // The world clocks' cities and their Windows time zones (widget_faces.cpp, WorldCities).
    private static readonly (string Name, string Zone, string Legacy)[] WorldCities =
    [
        ("Beijing", "China Standard Time", "北京"), ("Shanghai", "China Standard Time", "上海"),
        ("Hong Kong", "China Standard Time", "香港"), ("Taipei", "Taipei Standard Time", "台北"),
        ("Tokyo", "Tokyo Standard Time", "东京"), ("Seoul", "Korea Standard Time", "首尔"),
        ("Singapore", "Singapore Standard Time", "新加坡"), ("Bangkok", "SE Asia Standard Time", "曼谷"),
        ("New Delhi", "India Standard Time", "新德里"), ("Dubai", "Arabian Standard Time", "迪拜"),
        ("Moscow", "Russian Standard Time", "莫斯科"), ("Istanbul", "Turkey Standard Time", "伊斯坦布尔"),
        ("Cairo", "Egypt Standard Time", "开罗"), ("Johannesburg", "South Africa Standard Time", "约翰内斯堡"),
        ("Berlin", "W. Europe Standard Time", "柏林"), ("Paris", "Romance Standard Time", "巴黎"),
        ("London", "GMT Standard Time", "伦敦"), ("São Paulo", "E. South America Standard Time", "圣保罗"),
        ("New York", "Eastern Standard Time", "纽约"), ("Toronto", "Eastern Standard Time", "多伦多"),
        ("Chicago", "Central Standard Time", "芝加哥"), ("Denver", "Mountain Standard Time", "丹佛"),
        ("Los Angeles", "Pacific Standard Time", "洛杉矶"), ("Vancouver", "Pacific Standard Time", "温哥华"),
        ("Anchorage", "Alaskan Standard Time", "安克雷奇"), ("Honolulu", "Hawaiian Standard Time", "檀香山"),
        ("Sydney", "AUS Eastern Standard Time", "悉尼"), ("Melbourne", "AUS Eastern Standard Time", "墨尔本"),
        ("Auckland", "New Zealand Standard Time", "奥克兰"),
    ];

    internal static string CanonicalCity(string name) =>
        WorldCities.FirstOrDefault(c => c.Name == name || c.Legacy == name).Name ?? name;

    // WidgetCities: the widget's own choice where it made one, else the defaults.
    private static string[] CitiesOf(string kind, IReadOnlyList<string>? chosen)
    {
        string[] cities = kind == "digital" ? ["Tokyo", "London", "New York"] : ["Beijing", "Tokyo", "London", "New York"];
        for (int i = 0; i < cities.Length && chosen != null && i < chosen.Count; i++)
        {
            string city = CanonicalCity(chosen[i]);
            if (WorldCities.Any(c => c.Name == city)) cities[i] = city;
        }
        return cities;
    }

    // The time in a city, and how far it is from here: "今天 +1小时" (CityTime).
    private static (DateTime Time, string When) CityTime(string name, DateTime now)
    {
        var t = now;
        try
        {
            string zone = WorldCities.FirstOrDefault(c => c.Name == name).Zone;
            if (zone != null) t = TimeZoneInfo.ConvertTimeFromUtc(PreviewClock.Utc, TimeZoneInfo.FindSystemTimeZoneById(zone));
        }
        catch (Exception e) when (e is TimeZoneNotFoundException or InvalidTimeZoneException) { }
        double hours = Math.Round((t - now).TotalMinutes / 15) / 4;
        int dd = t.Date.CompareTo(now.Date);
        string offset = (hours >= 0 ? "+" : "") + hours.ToString("0.##", CultureInfo.InvariantCulture);
        string template = dd > 0 ? "Tomorrow {0} h" : dd < 0 ? "Yesterday {0} h" : "Today {0} h";
        return (t, Loc.F(template, offset));
    }

    public static FrameworkElement Face(string kind, string size, bool darkInk, Brush? photo = null, string material = "glass",
                                        IReadOnlyList<string>? cities = null, BarSettings? location = null)
    {
        var (w, h) = Size(size);
        var c = new Canvas { Width = w, Height = h, IsHitTestVisible = false };
        var p = material switch
        {
            "dusk" => Pal.Dusk(),
            "color" => kind == "weather" ? Pal.Sky() : Pal.Paper(),
            _ => Pal.For(darkInk),
        };
        if (material == "dusk")
        {
            c.Children.Add(new Rectangle
            {
                Width = w,
                Height = h,
                RadiusX = Design.RadiusXl,
                RadiusY = Design.RadiusXl,
                Fill = new SolidColorBrush(Color.FromArgb(56, 0, 0, 0)),
            });
        }
        else if (material == "color")
        {
            c.Children.Add(new Rectangle
            {
                Width = w,
                Height = h,
                RadiusX = Design.RadiusXl,
                RadiusY = Design.RadiusXl,
                Fill = kind == "weather" ? SkyBrush(location) : new SolidColorBrush(Colors.White),
            });
        }
        var now = WidgetLocations.ResolvePreviewTime(location, PreviewClock.Utc, PreviewClock.Now, CachedUtcOffsetSeconds(location));
        string? manualCity = WidgetLocations.DisplayCity(location, Loc.Chinese);
        switch (kind)
        {
            case "clock" when size == "small":
                ClockFace(c, w / 2, h / 2, h / 2 - 9, now, p.Face, p.Text, true, manualCity ?? Loc.T("Beijing"), p.Sub, p);
                break;
            case "clock":
                {
                    string[] names = CitiesOf(kind, cities);
                    double colW = (w - 2 * Pad) / 4, r = 31;
                    for (int i = 0; i < 4; i++)
                    {
                        var (t, when) = CityTime(names[i], now);
                        bool night = t.Hour is < 6 or >= 18;
                        double cx = Pad + colW * (i + 0.5), cy = (h - 2 * r - 42) / 2 + r - 2;
                        Color face = night ? p.NightFace : p.Face, ink = night ? Color.FromArgb(245, 255, 255, 255) : p.Text;
                        ClockFace(c, cx, cy, r, t, face, ink, false, null, ink, p);
                        Text(c, Loc.T(names[i]), cx - colW / 2, cy + r + 8, cx + colW / 2, cy + r + 26, Design.TypeBody, p.Text, 2, 1, p);
                        Text(c, when, cx - colW / 2, cy + r + 26, cx + colW / 2, cy + r + 42, Design.TypeCaption, p.Sub, 0, 1, p);
                    }
                    break;
                }
            case "digital":
                {
                    double leftW = size == "small" ? w - 2 * Pad : 150;
                    Text(c, manualCity ?? Loc.T("Local"), Pad + 2, Pad, Pad + leftW, Pad + 18, Design.TypeBody, p.Sub, 2, 0, p);
                    // Match the core's fixed daily size, with one DIP of glyph-rounding headroom.
                    double fit = TextWidth("00:00", Design.TypeHero, "TitleFont");
                    double timeW = leftW - 1;
                    double timeSize = fit > timeW ? Design.TypeHero * timeW / fit : Design.TypeHero;
                    Text(c, now.ToString("H:mm"), Pad, Pad + 22, Pad + leftW, Pad + 84, timeSize, p.Text, 2, 1, p);
                    Text(c, Loc.T(WeekLong[Weekday(now)]), Pad + 2, h - Pad - 40, Pad + leftW, h - Pad - 20, Design.TypeBody, p.Blue, 2, 0, p);
                    string dateText = Loc.English ? $"{Loc.T(Months[now.Month - 1])} {now.Day}" : $"{now.Month}月{now.Day}日";
                    Text(c, dateText, Pad + 2, h - Pad - 20, Pad + leftW, h - Pad, Design.TypeBody, p.Text, 0, 0, p);
                    if (size == "small") break;
                    double x0 = Pad + leftW + 8, rowH = (h - 2 * Pad) / 3;
                    string[] more = CitiesOf(kind, cities);
                    for (int i = 0; i < 3; i++)
                    {
                        double y = Pad + rowH * i;
                        var (t, when) = CityTime(more[i], now);
                        if (i > 0) Line(c, x0, y, w - Pad, y, A(p.Text, 0.12), 1);
                        Text(c, Loc.T(more[i]), x0, y + 4, w - Pad - 70, y + rowH / 2 + 2, Design.TypeBody, p.Text, 2, 0, p);
                        Text(c, when, x0, y + rowH / 2, w - Pad - 70, y + rowH - 4, Design.TypeCaption, p.Sub, 0, 0, p);
                        Text(c, t.ToString("H:mm"), w - Pad - 80, y, w - Pad, y + rowH, Design.TypeTitle, p.Text, 2, 2, p);
                    }
                    break;
                }
            case "calendar":
                Calendar(c, size, w, h, now, p);
                break;
            case "battery":
                {
                    double cx = w / 2, cy = h / 2 - 12, r = 44;
                    Arc(c, cx, cy, r, -90, 360, p.Track, 9, false);
                    if (!BarFace.HasBattery())
                    {
                        // A desktop: the ring full, the battery full and charging, plugged in (PaintBattery).
                        Arc(c, cx, cy, r, -90, 360, p.Green, 9, false);
                        var battery = new BatteryGlyph();
                        battery.Update(Design.IconWideWidth, p.Text, 100, true);
                        Canvas.SetLeft(battery, cx - battery.Width / 2);
                        Canvas.SetTop(battery, cy - battery.Height / 2);
                        c.Children.Add(battery);
                        Text(c, Loc.T("Plugged in"), 0, cy + r + 12, w, cy + r + 34, Design.TypeBody, p.Text, 2, 1, p);
                        break;
                    }
                    var (fill, charging, low) = BarFace.Battery();
                    var level = low ? p.Red : p.Green;
                    Arc(c, cx, cy, r, -90, 360 * fill, level, 9, true);
                    DrawIcon(c, Icon.DeviceLaptop, cx - 22, cy - 22, cx + 22, cy + 22, IconSize.Lg, p.Text);
                    string n = $"{Math.Round(fill * 100)}%";
                    double tw = TextWidth(n, Design.TypeTitle, "TitleFont"), bolt = charging ? 16 : 0, x0 = (w - tw - bolt) / 2;
                    if (charging) DrawIcon(c, Icon.Bolt, x0 - 2, cy + r + 10, x0 + bolt, cy + r + 36, IconSize.Sm, level);
                    Text(c, n, x0 + bolt, cy + r + 10, x0 + bolt + tw + 4, cy + r + 36, Design.TypeTitle, p.Text, 2, 0, p);
                    break;
                }
            case "bluetooth":
                {
                    // PaintBluetooth, with examples: the gallery does not read the devices.
                    (Icon Icon, string Name, int Pct)[] d =
                    [
                        (Icon.Headphones, Loc.T("Headphones"), 82), (Icon.Keyboard, Loc.T("Keyboard"), 64),
                        (Icon.Mouse, Loc.T("Mouse"), 18), (Icon.DeviceGamepad2, Loc.T("Gamepad"), 45),
                    ];
                    Color Col(int v) => v <= 20 ? p.Red : p.Green;
                    if (size == "small")
                    {
                        double cw = (w - 2 * Pad) / 2, ch = (h - 2 * Pad) / 2, r = 21;
                        for (int i = 0; i < 4; i++)
                        {
                            double cx = Pad + cw * (i % 2 + 0.5), cy = Pad + ch * (i / 2) + 26;
                            Arc(c, cx, cy, r, -90, 360, p.Track, 5, false);
                            Arc(c, cx, cy, r, -90, 360 * d[i].Pct / 100.0, Col(d[i].Pct), 5, true);
                            DrawIcon(c, d[i].Icon, cx - r, cy - r, cx + r, cy + r, IconSize.Sm, p.Text);
                            Text(c, $"{d[i].Pct}%", cx - cw / 2, cy + r + 4, cx + cw / 2, cy + r + 20, Design.TypeFootnote, p.Text, 2, 1, p);
                        }
                        break;
                    }
                    double rowH = (h - 2 * Pad) / 4;
                    for (int i = 0; i < 4; i++)
                    {
                        double mid = Pad + rowH * i + rowH / 2;
                        DrawIcon(c, d[i].Icon, Pad, mid - 12, Pad + 26, mid + 12, IconSize.Sm, p.Text);
                        Text(c, d[i].Name, Pad + 34, mid - 10, w - Pad - 112, mid + 10, Design.TypeBody, p.Text, 2, 0, p);
                        Fill(c, w - Pad - 106, mid - 3, w - Pad - 50, mid + 3, 3, p.Track);
                        Fill(c, w - Pad - 106, mid - 3, w - Pad - 106 + Math.Max(6, 56 * d[i].Pct / 100.0), mid + 3, 3, Col(d[i].Pct));
                        Text(c, $"{d[i].Pct}%", w - Pad - 46, mid - 10, w - Pad, mid + 10, Design.TypeBody, p.Text, 2, 2, p);
                    }
                    break;
                }
            case "music":
                {
                    // PaintMusicFace (widget_extra_faces.cpp), with an example track: the gallery plays nothing.
                    void Art(double l, double t, double s)
                    {
                        c.Children.Add(new Rectangle
                        {
                            Width = s,
                            Height = s,
                            RadiusX = s * 12 / 52,
                            RadiusY = s * 12 / 52,
                            Fill = new LinearGradientBrush
                            {
                                StartPoint = new Point(0, 0),
                                EndPoint = new Point(1, 1),
                                GradientStops = { new GradientStop { Color = Color.FromArgb(255, 0xFF, 0x7A, 0x59), Offset = 0 },
                                                  new GradientStop { Color = Color.FromArgb(255, 0x8B, 0x3F, 0xE0), Offset = 1 } },
                            },
                        });
                        Canvas.SetLeft(c.Children[^1], l);
                        Canvas.SetTop(c.Children[^1], t);
                        DrawIcon(c, Icon.Music, l, t, l + s, t + s, IconSize.Lg, Color.FromArgb(230, 255, 255, 255));
                    }
                    void Pause(double cx, double cy)
                    {
                        Fill(c, cx - 7.5, cy - 8.5, cx - 2.5, cy + 8.5, 1.8, p.Text);
                        Fill(c, cx + 2.5, cy - 8.5, cx + 7.5, cy + 8.5, 1.8, p.Text);
                    }
                    // NowPlayingLayoutFor (now_playing_card.cpp): the card's rows in the cell.
                    const double Edge = 16, PlayR = 20;
                    double art = Math.Round((h - 2 * Edge) * 52 / 122);
                    void Skips(double cy, double step)
                    {
                        foreach (int dir in new[] { -1, 1 })
                        {
                            double ox = w / 2 + dir * step;
                            foreach (double b in new[] { -9.5, 0.0 })
                            {
                                var tri = new Polygon { Fill = new SolidColorBrush(p.Text) };
                                tri.Points.Add(new Point(ox + dir * b, cy - 6));
                                tri.Points.Add(new Point(ox + dir * (b + 8.5), cy));
                                tri.Points.Add(new Point(ox + dir * b, cy + 6));
                                c.Children.Add(tri);
                            }
                        }
                    }
                    void Bars(double right, double mid)
                    {
                        double bw = 20.0 / 9, gap = (20 - 5 * bw) / 4;
                        double[] shape = [0.58, 0.86, 1.0, 0.80, 0.52]; // MusicBars::kShape
                        for (int i = 0; i < 5; i++)
                        {
                            double x = right - 20 + i * (bw + gap), bh = Math.Max(bw, 20 * shape[i]);
                            Fill(c, x, mid - bh / 2, x + bw, mid + bh / 2, bw / 2, Color.FromArgb(255, 0xFF, 0x7A, 0x59));
                        }
                    }
                    if (size == "small")
                    {
                        // PaintSmallMusic: the art and the bars, the track, the three controls a size down.
                        Art(Edge, Edge, 48);
                        Bars(w - Edge, Edge + 24);
                        Text(c, Loc.T("Sunset Drive"), Edge, Edge + 56, w - Edge, Edge + 75, Design.TypeBody, p.Text, 2, 0, p);
                        Text(c, "Atrium Radio", Edge, Edge + 75, w - Edge, Edge + 94, Design.TypeBody, p.Sub, 0, 0, p);
                        Skips(h - Edge - 14, 44);
                        Pause(w / 2, h - Edge - 14);
                        break;
                    }
                    Art(Edge, Edge, art);
                    double textX = Edge + art + 12, mid = Edge + art / 2, barsRight = w - Edge - 6, right = barsRight - 30;
                    Text(c, Loc.T("Sunset Drive"), textX, mid - 19, right, mid, Design.TypeBody, p.Text, 2, 0, p);
                    Text(c, "Atrium Radio", textX, mid + 1, right, mid + 20, Design.TypeBody, p.Sub, 0, 0, p);
                    Bars(barsRight, mid);
                    double cy = h - Edge - PlayR, ty = Edge + art + (cy - PlayR - Edge - art) * 16 / 30, l = Edge + 46, r = w - Edge - 46;
                    Text(c, "1:24", Edge, ty - 8, l - 6, ty + 8, Design.TypeCaption, p.Sub, 0, 0, p);
                    Text(c, "-2:05", r + 6, ty - 8, w - Edge, ty + 8, Design.TypeCaption, p.Sub, 0, 2, p);
                    Fill(c, l, ty - 2, r, ty + 2, 2, A(p.Text, 0.16));
                    Fill(c, l, ty - 2, l + (r - l) * 0.4, ty + 2, 2, p.Text);
                    Skips(cy, 56);
                    // The heart and the lyrics either side, as the card has them for NetEase.
                    DrawIcon(c, Icon.HeartFilled, w / 2 - 112 - 16, cy - 16, w / 2 - 112 + 16, cy + 16, IconSize.Sm, PanelInk.FromArgb(Design.ColorPink));
                    Text(c, Loc.T("Lyrics"), w / 2 + 112 - 16, cy - 10, w / 2 + 112 + 16, cy + 10, Design.TypeHeadline, p.Text, 2, 1, p);
                    Pause(w / 2, cy);
                    break;
                }
            case "deskfiles":
            case "deskapps":
                {
                    // PaintShelfFace, with examples: the gallery does not read the desktop.
                    (Icon Icon, string Name, uint Top, uint Bottom)[] items = kind == "deskapps"
                        ? [(Icon.World, "Browser", 0x5AC8FA, 0x0A84FF), (Icon.Mail, "Mail", 0x6AAEFF, 0x2D6BEA),
                           (Icon.Music, "Music", 0xFF6F91, 0xE0245E), (Icon.Folder, "File Explorer", 0xFFD66B, 0xF2A922),
                           (Icon.Terminal2, "Terminal", 0x5C6370, 0x2B2F36), (Icon.Note, "Notes", 0xFFE27A, 0xF5C400),
                           (Icon.Calculator, "Calculator", 0x8E9AAF, 0x4A5568), (Icon.Settings, "Settings", 0xA7AFBC, 0x67707D)]
                        : [(Icon.File, "Report.docx", 0x6AAEFF, 0x2D6BEA), (Icon.Photo, "Photo.jpg", 0xFFB86B, 0xF0623A),
                           (Icon.Folder, "Projects", 0xFFD66B, 0xF2A922), (Icon.File, "Budget.xlsx", 0x7CDB8A, 0x30B158),
                           (Icon.File, "Notes.txt", 0xB8C2CC, 0x7A8592), (Icon.Folder, "Downloads", 0xFFD66B, 0xF2A922),
                           (Icon.Photo, "Screenshot.png", 0x8CD3FF, 0x3A8DDE), (Icon.File, "Slides.pptx", 0xFF7A70, 0xE5383B)];
                    // GridOf (widget_extra_faces.cpp): whole cells inside the widgets' 16 of padding.
                    const double Edge = 16;
                    double top = Edge, icon;
                    int cols, rows;
                    bool names = true;
                    if (kind == "deskfiles")
                    {
                        Text(c, Loc.T("Desktop Files"), Edge + 1, Edge - 2, w - Edge - 40, Edge + 16, Design.TypeBody, p.Sub, 2, 0, p);
                        Text(c, "8", w - Edge - 40, Edge - 1, w - Edge - 1, Edge + 16, Design.TypeCaption, p.Sub, 0, 2, p);
                        top += 26;
                        if (size == "large")
                        {
                            double x = Edge;
                            const double PillH = Design.ControlButtonHeightSmall;
                            foreach (var (label, on) in new[] { ("All", true), ("Documents", false), ("Pictures", false), ("Folders", false) })
                            {
                                string t = Loc.T(label);
                                double pw = TextWidth(t, Design.TypeFootnote, on ? "TitleFont" : "TextFont") + 2 * Design.ControlButtonPadXSmall;
                                Fill(c, x, top, x + pw, top + PillH, PillH / 2, on ? p.Blue : p.Face);
                                Text(c, t, x, top, x + pw, top + PillH, Design.TypeFootnote, on ? p.OnAccent : p.Sub, on ? 2 : 0, 1, p);
                                x += pw + Design.SpaceXs;
                            }
                            top += 30;
                        }
                        cols = 5;
                        icon = size == "large" ? 40 : 32;
                    }
                    else
                    {
                        cols = size == "small" ? 3 : 4;
                        icon = size == "small" ? 36 : size == "large" ? 48 : 40;
                        names = size != "small";
                    }
                    double room = h - Edge - top;
                    rows = size == "small" && kind == "deskapps" ? 3 : Math.Max(1, (int)(room / (icon + (names ? 22 : 12))));
                    double cellW = (w - 2 * Edge) / cols, cellH = room / rows;
                    int count = Math.Min(items.Length, cols * rows - 1); // the last cell adds (PaintAddCell)
                    for (int i = 0; i < count; i++)
                    {
                        double x = Edge + i % cols * cellW, y = top + i / cols * cellH, cx = x + cellW / 2;
                        double iy = y + (cellH - icon - (names ? 18 : 0)) / 2;
                        var g = MiniIcon(items[i].Icon, items[i].Top, items[i].Bottom, icon);
                        Canvas.SetLeft(g, cx - icon / 2);
                        Canvas.SetTop(g, iy);
                        c.Children.Add(g);
                        if (names) Text(c, Loc.T(items[i].Name), x + 2, iy + icon + 3, x + cellW - 2, iy + icon + 18, Design.TypeCaption, p.Text, 0, 1, p);
                    }
                    {
                        double x = Edge + count % cols * cellW, y = top + count / cols * cellH, cx = x + cellW / 2;
                        double iy = y + (cellH - icon - (names ? 18 : 0)) / 2;
                        c.Children.Add(new Rectangle
                        {
                            Width = icon,
                            Height = icon,
                            RadiusX = icon * 0.24,
                            RadiusY = icon * 0.24,
                            Stroke = new SolidColorBrush(A(p.Text, 0.28)),
                            StrokeThickness = 1,
                            StrokeDashArray = [4, 3],
                        });
                        Canvas.SetLeft(c.Children[^1], cx - icon / 2);
                        Canvas.SetTop(c.Children[^1], iy);
                        DrawIcon(c, Icon.Plus, cx - icon / 2, iy, cx + icon / 2, iy + icon, IconSize.Md, p.Sub);
                    }
                    break;
                }
            case "network":
                {
                    // PaintNetwork, with example data: the gallery reads no counters itself.
                    double down = 12.4 * 1024 * 1024, up = 1.2 * 1024 * 1024;
                    var downInk = p.Icon == Ink.Mono ? A(p.Text, 0.95) : p.Blue;
                    var upInk = p.Icon == Ink.Mono ? A(p.Text, 0.5) : p.Orange;
                    double[] downCurve = Curve(0, down * 0.92), upCurve = Curve(7, up * 0.92);
                    double graphTop = GraphTop(downCurve, upCurve);
                    bool compact = size == "small";
                    double pad = compact ? Pad : 16;
                    Text(c, Loc.T("Network"), pad + 1, pad - 2, w - pad - 40, pad + 16, compact ? Design.TypeFootnote : Design.TypeBody, p.Sub, 2, 0, p);
                    if (!compact) Text(c, Loc.T("Ethernet · 1.0 Gbps"), w / 2 - 60, pad - 1, w - pad - 1, pad + 16, Design.TypeCaption, p.Sub, 0, 2, p);
                    // A rate: its arrow, the value, the unit on the same baseline (MiSans: 1.044 em down).
                    void Rate(double top, double bottom, double bps, bool outRate, double font, double unitSize)
                    {
                        double cy = (top + bottom) / 2;
                        var mark = ArrowGlyph.Create(font, !outRate, outRate ? upInk : downInk);
                        Canvas.SetLeft(mark, pad);
                        Canvas.SetTop(mark, cy - mark.Height / 2);
                        c.Children.Add(mark);
                        double x = pad + mark.Width + Design.SpaceXs;
                        string value = (bps / 1024 / 1024).ToString("0.0", CultureInfo.InvariantCulture);
                        Text(c, value, x, top, w - pad, bottom, font, p.Text, 2, 0, p);
                        double tw = TextWidth(value, font, "TitleFont"), shift = 0.381 * (font - unitSize);
                        Text(c, "MB/s", x + tw + 4, top + shift, x + tw + 4 + unitSize * 5, bottom + shift, unitSize, p.Sub, 2, 0, p);
                    }
                    if (compact)
                    {
                        Rate(32, 60, down, false, Design.TypeTitle, Design.TypeCaption);
                        Rate(62, 84, up, true, Design.TypeHeadline, Design.TypeCaption);
                        Line(c, pad, 126, w - pad, 126, p.Track, 1);
                        GraphLine(c, downCurve, graphTop, pad, 90, w - pad, 126, downInk);
                        GraphLine(c, upCurve, graphTop, pad, 90, w - pad, 126, upInk);
                        Text(c, Loc.T("Ethernet"), pad + 1, h - pad - 14, w - pad, h - pad + 1, Design.TypeCaption, p.Sub, 0, 0, p);
                        break;
                    }
                    Rate(34, 72, down, false, Design.TypeLargeTitle, Design.TypeFootnote);
                    Rate(74, 96, up, true, Design.TypeTitle, Design.TypeCaption);
                    Line(c, pad, 136, w - pad, 136, p.Track, 1);
                    GraphLine(c, downCurve, graphTop, pad, 102, w - pad, 136, downInk);
                    GraphLine(c, upCurve, graphTop, pad, 102, w - pad, 136, upInk);
                    Text(c, Loc.T("Received 1.24 GB · Sent 86.0 MB this session"), pad, 140, w - pad, 154, Design.TypeCaption, p.Sub, 0, 0, p);
                    break;
                }
            case "system":
                {
                    (string Name, double V, string Detail)[] g =
                    [
                        ("CPU", 0.23, Loc.T("CPU")), (Loc.T("Memory"), 0.58, "9.2 / 16 GB"), (Loc.T("Disk"), 0.74, Loc.T("214 GB free")),
                    ];
                    Color Col(double v) => v >= 0.9 ? p.Red : v >= 0.7 ? p.Orange : p.Green;
                    if (size == "small")
                    {
                        Text(c, Loc.T("System"), Pad + 2, Pad - 2, w - Pad, Pad + 16, Design.TypeBody, p.Sub, 2, 0, p);
                        double rowH = (h - 2 * Pad - 18) / 3;
                        for (int i = 0; i < 3; i++)
                        {
                            double y = Pad + 18 + rowH * i;
                            Text(c, g[i].Name, Pad + 2, y + 2, w / 2, y + 22, Design.TypeBody, p.Text, 2, 0, p);
                            Text(c, $"{Math.Round(g[i].V * 100)}%", w / 2, y + 2, w - Pad - 2, y + 22, Design.TypeBody, p.Text, 2, 2, p);
                            Fill(c, Pad + 2, y + 26, w - Pad - 2, y + 32, 3, p.Track);
                            Fill(c, Pad + 2, y + 26, Pad + 2 + Math.Max(6, (w - 2 * Pad - 4) * g[i].V), y + 32, 3, Col(g[i].V));
                        }
                        break;
                    }
                    double colW = (w - 2 * Pad) / 3, r = 34, cy = Pad + 6 + r;
                    for (int i = 0; i < 3; i++)
                    {
                        double cx = Pad + colW * (i + 0.5);
                        Arc(c, cx, cy, r, -90, 360, p.Track, 8, false);
                        Arc(c, cx, cy, r, -90, 360 * g[i].V, Col(g[i].V), 8, true);
                        Text(c, $"{Math.Round(g[i].V * 100)}%", cx - r, cy - 12, cx + r, cy + 12, Design.TypeHeadline, p.Text, 2, 1, p);
                        Text(c, g[i].Name, cx - colW / 2, cy + r + 8, cx + colW / 2, cy + r + 26, Design.TypeBody, p.Text, 2, 1, p);
                        Text(c, g[i].Detail, cx - colW / 2, cy + r + 26, cx + colW / 2, cy + r + 42, Design.TypeCaption, p.Sub, 0, 1, p);
                    }
                    break;
                }
            case "notes":
                Text(c, Loc.T("Notes"), Pad + 2, Pad - 2, w - Pad, Pad + 18, Design.TypeBody, p.Orange, 2, 0, p);
                Paragraph(c,
                    size == "small"
                        ? Loc.T("Design review by Friday\nChange the wallpaper")
                        : Loc.T("Design review by Friday\nChange the wallpaper\nTry the frosted preset"),
                    Pad + 2, Pad + 24, w - Pad - 2, h - Pad, 13.5, p.Text);
                break;
            case "reminders":
                {
                    (string Text, bool Done)[] items =
                    [
                        (Loc.T("Take desktop screenshots"), false),
                        (Loc.T("Tidy this week's meeting notes"), false),
                        (Loc.T("Book weekend movie tickets"), true),
                    ];
                    Text(c, Loc.T("Reminders"), Pad + 2, Pad - 2, w - Pad - 40, Pad + 18, Design.TypeBody, p.Orange, 2, 0, p);
                    Text(c, "2", w - Pad - 48, Pad - 6, w - Pad - 2, Pad + 22, Design.TypeTitle, p.Orange, 2, 2, p);
                    const double RowH = 27, Top = Pad + 28;
                    int slots = Math.Max(1, (int)((h - Pad - Top) / RowH));
                    int shown = 0;
                    foreach (var it in items)
                    {
                        if (shown >= slots - 1) break;
                        double y = Top + RowH * shown, cy = y + RowH / 2;
                        const double Box = Design.ControlCheckboxSize;
                        double cx0 = Pad, cy0 = cy - Box / 2;
                        // The control library's check box: a circle, the accent (here orange) with a check when done.
                        var box = new Ellipse
                        {
                            Width = Box,
                            Height = Box,
                            Fill = new SolidColorBrush(it.Done ? p.Orange : p.Face),
                            Stroke = it.Done ? null : new SolidColorBrush(p.Faint),
                            StrokeThickness = 1,
                        };
                        Canvas.SetLeft(box, cx0);
                        Canvas.SetTop(box, cy0);
                        c.Children.Add(box);
                        if (it.Done) DrawIcon(c, Icon.Check, cx0, cy0, cx0 + Box, cy0 + Box, IconSize.Xs, p.OnAccent);

                        Text(c, it.Text, Pad + 26, y, w - Pad, y + RowH, Design.TypeBody, it.Done ? p.Sub : p.Text, 0, 0, p);
                        if (it.Done) Line(c, Pad + 26, cy, Math.Min(w - Pad, Pad + 26 + TextWidth(it.Text, Design.TypeBody, "TextFont")), cy, p.Sub, 1);
                        shown++;
                    }
                    if (shown < slots)
                    {
                        double y = Top + RowH * shown;
                        Text(c, "+", Pad - 1, y, Pad + 19, y + RowH, Design.TypeHeadline, p.Faint, 0, 1, p);
                        Text(c, Loc.T("New Reminder"), Pad + 26, y, w - Pad, y + RowH, Design.TypeBody, p.Faint, 0, 0, p);
                    }
                    break;
                }
            case "photos":
                c.Children.Add(new Rectangle { Width = w, Height = h, RadiusX = Design.RadiusXl, RadiusY = Design.RadiusXl, Fill = photo });
                break;
            case "weather":
                Weather(c, size, w, h, p, manualCity, location);
                break;
        }
        return c;
    }

    // Keep a preview face while its displayed data is unchanged. This only invalidates an
    // existing render request; it does not add a clock or a polling timer to the gallery.
    public static long Stamp(string kind) => kind switch
    {
        "battery" => BatteryStamp(),
        "clock" or "digital" or "weather" => WeatherStamp(),
        _ => 0,
    };

    private static long BatteryStamp()
    {
        var (fill, charging, low) = BarFace.Battery();
        return (long)Math.Round(fill * 100) | (charging ? 128L : 0) | (low ? 256L : 0);
    }

    // ---- The calendar: small, medium, and the large month with a lunar day under every date ----

    private static readonly ChineseLunisolarCalendar Lunar = new();
    private static readonly string[] LunarMonths = ["正", "二", "三", "四", "五", "六", "七", "八", "九", "十", "冬", "腊"];

    private static string LunarDay(int d)
    {
        string[] digits = ["一", "二", "三", "四", "五", "六", "七", "八", "九", "十"];
        if (d == 10) return "初十";
        if (d == 20) return "二十";
        if (d == 30) return "三十";
        return (d < 10 ? "初" : d < 20 ? "十" : d < 30 ? "廿" : "三") + digits[(d - 1) % 10];
    }

    // (month, day, leap) of a date in the Chinese calendar.
    private static (int M, int D, bool Leap) ToLunar(DateTime t)
    {
        try
        {
            int y = Lunar.GetYear(t), m = Lunar.GetMonth(t), d = Lunar.GetDayOfMonth(t), leap = Lunar.GetLeapMonth(y);
            bool isLeap = leap > 0 && m == leap;
            if (leap > 0 && m >= leap) m--;
            return (m, d, isLeap);
        }
        catch (ArgumentOutOfRangeException) { return (1, 1, false); }
    }

    internal static string LunarMonthDay(DateTime t)
    {
        var (m, d, leap) = ToLunar(t);
        if (Loc.English) return $"Lunar {m}/{d}";
        return (leap ? "闰" : "") + LunarMonths[Math.Clamp(m, 1, 12) - 1] + "月" + LunarDay(d);
    }

    // ChineseCalendar::Line: "农历丙午年 九月廿三" ("Lunar 9/23" in English).
    internal static string LunarLine(DateTime t)
    {
        const string Stems = "甲乙丙丁戊己庚辛壬癸", Branches = "子丑寅卯辰巳午未申酉戌亥";
        if (Loc.English) return LunarMonthDay(t);
        try
        {
            int n = Lunar.GetSexagenaryYear(t);
            return $"农历{Stems[(n - 1) % 10]}{Branches[(n - 1) % 12]}年 {LunarMonthDay(t)}";
        }
        catch (ArgumentOutOfRangeException) { return ""; }
    }

    // ChineseCalendar::DayLabel: the festivals, else the day (the month's name on its first day).
    internal static string DayLabel(DateTime t, out bool festival)
    {
        festival = true;
        if (t.Month == 1 && t.Day == 1) return Loc.T("New Year's Day");
        if (t.Month == 5 && t.Day == 1) return Loc.T("Labour Day");
        if (t.Month == 10 && t.Day == 1) return Loc.T("National Day");
        var (m, d, leap) = ToLunar(t);
        if (!leap)
        {
            (int M, int D, string Name)[] fests =
            [
                (1, 1, Loc.T("Spring Festival")), (1, 15, Loc.T("Lantern Festival")), (5, 5, Loc.T("Dragon Boat Festival")),
                (7, 7, Loc.T("Qixi Festival")), (8, 15, Loc.T("Mid-Autumn Festival")), (9, 9, Loc.T("Double Ninth Festival")),
                (12, 8, Loc.T("Laba Festival")),
            ];
            foreach (var (fm, fd, name) in fests)
            {
                if (fm == m && fd == d) return Loc.T(name);
            }
            if (m == 12 && ToLunar(t.AddDays(1)) is (1, 1, false)) return Loc.T("New Year's Eve");
        }
        festival = false;
        if (Loc.English) return "";
        return d == 1 ? (leap ? "闰" : "") + LunarMonths[Math.Clamp(m, 1, 12) - 1] + "月" : LunarDay(d);
    }

    private static int Weekday(DateTime t) => ((int)t.DayOfWeek + 6) % 7; // 0 = Monday

    private static void Calendar(Canvas c, string size, double w, double h, DateTime now, Pal p)
    {
        int first = ((int)CultureInfo.CurrentCulture.DateTimeFormat.FirstDayOfWeek + 6) % 7; // 0 = Monday
        var firstDay = new DateTime(now.Year, now.Month, 1);
        int lead = (Weekday(firstDay) - first + 7) % 7, days = DateTime.DaysInMonth(now.Year, now.Month);
        if (size == "large")
        {
            Text(c, Loc.T(Months[now.Month - 1]), Pad + 4, Pad, w / 2, Pad + 22, Design.TypeHeadline, p.Blue, 2, 0, p);
            string lunarHeader = Loc.English ? $"{now.Year} · {LunarMonthDay(now)}" : $"{now.Year}年 · 农历{LunarMonthDay(now)}";
            Text(c, lunarHeader, w / 2 - 40, Pad, w - Pad - 4, Pad + 22, Design.TypeFootnote, p.Sub, 0, 2, p);
            double gx = Pad, cw = (w - 2 * Pad) / 7, y = Pad + 28;
            for (int i = 0; i < 7; i++)
                Text(c, Loc.T(WeekShort[(first + i) % 7]), gx + i * cw, y, gx + (i + 1) * cw, y + 16, Design.TypeCaption, p.Sub, 2, 1, p);
            y += 20;
            int rows = (lead + days + 6) / 7;
            double rh = (h - Pad - y) / Math.Max(rows, 5);
            for (int d = 1; d <= days; d++)
            {
                int cell = lead + d - 1;
                double x0 = gx + cell % 7 * cw, y0 = y + cell / 7 * rh, cx = x0 + cw / 2;
                bool today = d == now.Day, weekend = (first + cell % 7) % 7 >= 5;
                if (today) Fill(c, cx - 18, y0 + 1, cx + 18, y0 + rh - 1, 10, p.Blue);
                var ink = today ? p.OnAccent : weekend ? p.Sub : p.Text;
                Text(c, d.ToString(), x0, y0, x0 + cw, y0 + rh * 0.56, Design.TypeBody, ink, 2, 1, p, halo: !today);
                string label = DayLabel(new DateTime(now.Year, now.Month, d), out bool festival);
                Text(c, label, x0, y0 + rh * 0.48, x0 + cw, y0 + rh - 5, Design.TypeCaption,
                    today ? A(p.OnAccent, 0.85) : festival ? p.Blue : p.Sub, 0, 1, p, halo: !today);
            }
            return;
        }
        double leftW = size == "small" ? w - 2 * Pad : 126;
        Text(c, Loc.T(WeekLong[Weekday(now)]), Pad + 2, Pad, Pad + leftW, Pad + 20, Design.TypeBody, p.Blue, 2, 0, p);
        Text(c, now.Day.ToString(), Pad, Pad + 16, Pad + leftW, Pad + 80, Design.TypeHero, p.Text, 0, 0, p);
        string todayLabel = DayLabel(now, out bool fest);
        string lunarToday = Loc.English ? LunarMonthDay(now) : Loc.F("Lunar {0}", LunarMonthDay(now));
        Text(c, lunarToday, Pad + 2, h - Pad - 40, Pad + leftW, h - Pad - 20, Design.TypeBody, p.Text, 2, 0, p);
        Text(c, fest ? todayLabel : (Loc.English ? $"{now.Year} {Loc.T(Months[now.Month - 1])}" : $"{now.Year}年{Loc.T(Months[now.Month - 1])}"),
             Pad + 2, h - Pad - 20, Pad + leftW, h - Pad, Design.TypeFootnote, fest ? p.Blue : p.Sub, 0, 0, p);
        if (size == "small") return;
        double gx2 = Pad + leftW + 6, gw = w - Pad - gx2, cw2 = gw / 7;
        Text(c, Loc.T(Months[now.Month - 1]), gx2 + 4, Pad - 1, gx2 + gw, Pad + 17, Design.TypeBody, p.Blue, 2, 0, p);
        double yy = Pad + 20;
        for (int i = 0; i < 7; i++)
            Text(c, Loc.T(WeekShort[(first + i) % 7]), gx2 + i * cw2, yy, gx2 + (i + 1) * cw2, yy + 14, Design.TypeCaption, p.Sub, 2, 1, p);
        yy += 16;
        int rows2 = (lead + days + 6) / 7;
        double rh2 = Math.Min(17, (h - Pad - yy) / rows2);
        for (int d = 1; d <= days; d++)
        {
            int cell = lead + d - 1;
            double x0 = gx2 + cell % 7 * cw2, y0 = yy + cell / 7 * rh2, cx = x0 + cw2 / 2, cy = y0 + rh2 / 2;
            bool today = d == now.Day, weekend = (first + cell % 7) % 7 >= 5;
            if (today) Circle(c, cx, cy, rh2 / 2 + 0.5, p.Blue);
            Text(c, d.ToString(), x0, cy - rh2 / 2, x0 + cw2, cy + rh2 / 2, Design.TypeCaption,
                 today ? p.OnAccent : weekend ? p.Sub : p.Text, 2, 1, p, halo: !today);
        }
    }

    // ---- The analogue face: numbers or ticks, hands with a thin neck, the orange second hand ----

    private static void ClockFace(Canvas c, double cx, double cy, double radius, DateTime t, Color face, Color ink, bool numbers,
                                  string? label, Color labelInk, Pal p)
    {
        Circle(c, cx, cy, radius, face);
        for (int hr = 1; hr <= 12; hr++)
        {
            double a = (hr * 30 - 90) * Math.PI / 180;
            if (numbers)
            {
                double r = radius * 0.78, fs = radius * 0.21, x = cx + r * Math.Cos(a), y = cy + r * Math.Sin(a);
                Text(c, hr.ToString(), x - fs, y - fs * 0.72, x + fs, y + fs * 0.72, fs, ink, 2, 1, p);
            }
            else
            {
                double r0 = radius * 0.80, r1 = radius * 0.92;
                Line(c, cx + r0 * Math.Cos(a), cy + r0 * Math.Sin(a), cx + r1 * Math.Cos(a), cy + r1 * Math.Sin(a),
                    A(ink, hr % 3 != 0 ? 0.45 : 0.9), Math.Max(1, radius * 0.045));
            }
        }
        if (label != null) Text(c, label, cx - radius, cy + radius * 0.26, cx + radius, cy + radius * 0.26 + radius * 0.2, radius * 0.15, labelInk, 2, 1, p);
        double sec = t.Second, min = t.Minute + sec / 60, hour = t.Hour % 12 + min / 60;
        void Hand(double angle, double length, double width)
        {
            double a = (angle - 90) * Math.PI / 180, neck = radius * 0.16, dx = Math.Cos(a), dy = Math.Sin(a);
            Line(c, cx, cy, cx + dx * neck, cy + dy * neck, ink, Math.Max(1.2, width * 0.36));
            Line(c, cx + dx * neck, cy + dy * neck, cx + dx * length, cy + dy * length, ink, width);
        }
        Hand(hour * 30, radius * 0.52, Math.Max(2.5, radius * 0.075));
        Hand(min * 6, radius * 0.80, Math.Max(2.5, radius * 0.075));
        Circle(c, cx, cy, Math.Max(2.2, radius * 0.055), ink);
        double sa = (sec * 6 - 90) * Math.PI / 180;
        Line(c, cx - Math.Cos(sa) * radius * 0.18, cy - Math.Sin(sa) * radius * 0.18,
            cx + Math.Cos(sa) * radius * 0.86, cy + Math.Sin(sa) * radius * 0.86, p.Orange, Math.Max(1, radius * 0.02));
        Circle(c, cx, cy, Math.Max(1.8, radius * 0.04), p.Orange);
    }

    // ---- Drawing helpers (Canvas in surface.cpp) ----

    // An app's icon drawn here: a rounded square in its colours with its symbol (the gallery reads no icons).
    private static Grid MiniIcon(Icon icon, uint top, uint bottom, double size)
    {
        static Color Rgb(uint c) => Color.FromArgb(255, (byte)(c >> 16), (byte)(c >> 8), (byte)c);
        var g = new Grid { Width = size, Height = size, IsHitTestVisible = false };
        g.Children.Add(new Border
        {
            CornerRadius = new CornerRadius(size * 0.23),
            Background = new LinearGradientBrush
            {
                StartPoint = new Point(0, 0),
                EndPoint = new Point(0, 1),
                GradientStops = { new GradientStop { Color = Rgb(top), Offset = 0 }, new GradientStop { Color = Rgb(bottom), Offset = 1 } },
            },
        });
        g.Children.Add(Icons.Create(icon, IconSize.Md, new SolidColorBrush(Colors.White)));
        return g;
    }

    private static Color A(Color c, double a) => Color.FromArgb((byte)Math.Round(c.A * a), c.R, c.G, c.B);

    // weight: 0 regular, 1 medium, 2 semibold; align 0 left, 1 centre, 2 right; one line, centred in the rect.
    // On glass, Body and below a regular is set a step heavier (GlassWeight), and every line has its halo below.
    private static void Text(Canvas c, string s, double l, double t, double r, double b, double size, Color ink, int weight, int align, Pal p, bool halo = true)
    {
        if (size <= Design.TypeBody && weight == 0) weight = 1; // GlassWeight: text up to Body rises a weight on the glass
        string font = weight switch { 0 => "TextFont", 1 => "EmphasisFont", _ => "TitleFont" };
        double o = 0.6;
        for (int pass = halo ? 0 : 1; pass < 2; pass++)
        {
            var tb = new TextBlock
            {
                Text = s,
                FontSize = size,
                Foreground = new SolidColorBrush(pass == 0 ? A(p.Halo, ink.A / 255.0) : ink),
                FontFamily = (FontFamily)Application.Current.Resources[font],
                TextWrapping = TextWrapping.NoWrap,
                TextAlignment = align == 1 ? TextAlignment.Center : align == 2 ? TextAlignment.Right : TextAlignment.Left,
                VerticalAlignment = VerticalAlignment.Center,
                IsTextScaleFactorEnabled = false,
            };
            // Left-aligned lines may run past their box (DirectWrite lays them out unwrapped too); the others align in it.
            if (align != 0) tb.Width = Math.Max(1, r - l);
            Typography.SetNumeralAlignment(tb, FontNumeralAlignment.Tabular);
            // Centred in its box: MiSans' line box is 1.326 em with the figures in its middle.
            double line = size * 1.326;
            tb.Height = line;
            Canvas.SetLeft(tb, l);
            Canvas.SetTop(tb, t + (b - t - line) / 2 + (pass == 0 ? o : 0));
            c.Children.Add(tb);
        }
    }

    private static double TextWidth(string s, double size, string font)
    {
        var tb = new TextBlock { Text = s, FontSize = size, FontFamily = (FontFamily)Application.Current.Resources[font], IsTextScaleFactorEnabled = false };
        Typography.SetNumeralAlignment(tb, FontNumeralAlignment.Tabular);
        tb.Measure(new Size(double.PositiveInfinity, double.PositiveInfinity));
        return tb.DesiredSize.Width;
    }

    private static void Paragraph(Canvas c, string s, double l, double t, double r, double b, double size, Color ink)
    {
        var tb = new TextBlock
        {
            Text = s,
            FontSize = size,
            Foreground = new SolidColorBrush(ink),
            FontFamily = (FontFamily)Application.Current.Resources["TextFont"],
            TextWrapping = TextWrapping.Wrap,
            Width = r - l,
            MaxHeight = b - t,
            IsTextScaleFactorEnabled = false,
        };
        Canvas.SetLeft(tb, l);
        Canvas.SetTop(tb, t);
        c.Children.Add(tb);
    }

    private static void DrawIcon(Canvas c, Icon icon, double l, double t, double r, double b, IconSize size, Color ink)
    {
        var path = Icons.Create(icon, size, new SolidColorBrush(ink));
        Canvas.SetLeft(path, (l + r - path.Width) / 2);
        Canvas.SetTop(path, (t + b - path.Height) / 2);
        c.Children.Add(path);
    }

    private static void Circle(Canvas c, double cx, double cy, double r, Color fill)
    {
        var e = new Ellipse { Width = 2 * r, Height = 2 * r, Fill = new SolidColorBrush(fill) };
        Canvas.SetLeft(e, cx - r);
        Canvas.SetTop(e, cy - r);
        c.Children.Add(e);
    }

    private static void Fill(Canvas c, double l, double t, double r, double b, double radius, Color fill)
    {
        var e = new Rectangle { Width = Math.Max(0, r - l), Height = Math.Max(0, b - t), RadiusX = radius, RadiusY = radius, Fill = new SolidColorBrush(fill) };
        Canvas.SetLeft(e, l);
        Canvas.SetTop(e, t);
        c.Children.Add(e);
    }

    private static void Line(Canvas c, double x1, double y1, double x2, double y2, Color ink, double width) =>
        c.Children.Add(new Line
        {
            X1 = x1,
            Y1 = y1,
            X2 = x2,
            Y2 = y2,
            Stroke = new SolidColorBrush(ink),
            StrokeThickness = width,
            StrokeStartLineCap = PenLineCap.Round,
            StrokeEndLineCap = PenLineCap.Round
        });

    // One series of the traffic graph, its newest second on the right edge.
    private static void GraphLine(Canvas c, double[] v, double top, double l, double t, double r, double b, Color ink)
    {
        if (v.Length < 2) return;
        var line = new Polyline
        {
            Stroke = new SolidColorBrush(ink),
            StrokeThickness = 1.6,
            StrokeLineJoin = PenLineJoin.Round,
            StrokeStartLineCap = PenLineCap.Round,
            StrokeEndLineCap = PenLineCap.Round,
        };
        double step = (r - l) / (v.Length - 1);
        for (int i = 0; i < v.Length; i++)
            line.Points.Add(new Point(l + step * i, b - (b - t) * Math.Min(v[i], top) / top));
        c.Children.Add(line);
        Circle(c, r, b - (b - t) * Math.Min(v[^1], top) / top, 1.8, ink);
    }

    // The graph's top: the peak rounded up to 1, 2 or 5 times a power of ten, with an idle floor.
    private static double GraphTop(params double[][] series)
    {
        double peak = 0;
        foreach (double[] s in series) foreach (double v in s) peak = Math.Max(peak, v);
        if (peak <= 16384) return 16384;
        double e = Math.Pow(10, Math.Floor(Math.Log10(peak))), m = peak / e;
        return (m <= 1 ? 1 : m <= 2 ? 2 : m <= 5 ? 5 : 10) * e;
    }

    // A plausible minute of traffic for the gallery's example: two slow waves over a floor.
    private static double[] Curve(int seed, double peak)
    {
        double[] v = new double[60];
        for (int i = 0; i < v.Length; i++)
            v[i] = Math.Max(0.02, 0.55 + Math.Sin((i + seed) * 0.28) * 0.5 + Math.Sin((i + seed) * 0.11 + 1.7) * 0.35) * peak;
        return v;
    }

    // An arc from `from` degrees (0 = right, -90 = top) over `sweep`, clockwise.
    private static void Arc(Canvas c, double cx, double cy, double r, double from, double sweep, Color ink, double width, bool caps)
    {
        if (sweep <= 0.01) return;
        if (sweep >= 359.99)
        {
            var ring = new Ellipse { Width = 2 * r + width, Height = 2 * r + width, Stroke = new SolidColorBrush(ink), StrokeThickness = width };
            Canvas.SetLeft(ring, cx - r - width / 2);
            Canvas.SetTop(ring, cy - r - width / 2);
            c.Children.Add(ring);
            return;
        }
        Point At(double deg) => new(cx + r * Math.Cos(deg * Math.PI / 180), cy + r * Math.Sin(deg * Math.PI / 180));
        var f = new PathFigure { StartPoint = At(from), IsClosed = false, IsFilled = false };
        f.Segments.Add(new ArcSegment { Point = At(from + sweep), Size = new Size(r, r), SweepDirection = SweepDirection.Clockwise, IsLargeArc = sweep > 180 });
        c.Children.Add(new Path
        {
            Data = new PathGeometry { Figures = { f } },
            Stroke = new SolidColorBrush(ink),
            StrokeThickness = width,
            StrokeStartLineCap = caps ? PenLineCap.Round : PenLineCap.Flat,
            StrokeEndLineCap = caps ? PenLineCap.Round : PenLineCap.Flat,
        });
    }
}
