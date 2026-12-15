using System.Collections.ObjectModel;
using System.Runtime.InteropServices.WindowsRuntime;
using Microsoft.UI;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Markup;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using Windows.UI;

namespace Atrium.Settings;

// An app kept on the menu bar (menuBarApps): its icon and name, and buttons to reorder or remove it.
public sealed partial class MenuBarAppVm : AppRowVm
{
    private readonly MainWindow _owner;

    internal MenuBarAppVm(MainWindow owner, PinnedApp app)
    {
        _owner = owner;
        App = app;
        Title = app.Name.Length > 0 ? app.Name : app.Path.Length > 0 ? System.IO.Path.GetFileNameWithoutExtension(app.Path) : app.Aumid;
        if (Title.Length == 0) Title = app.Aumid;
        IconSource = app.Path.Length > 0 ? app.Path : @"shell:AppsFolder\" + app.Aumid;
        UpName = Loc.F("Move up {0}", Title);
        DownName = Loc.F("Move down {0}", Title);
        RemoveName = Loc.F("Remove {0}", Title);
    }

    internal PinnedApp App { get; }
    private (ImageSource Source, Color Ink, WriteableBitmap Bitmap)? _template;

    // Same edge samples and transparency as MenuBarMask. Keep the app picker in its original colours.
    private static bool IsPlainGlyph(byte[] data)
    {
        bool light = true, dark = true;
        for (int i = 0; i + 3 < data.Length; i += 4)
        {
            int a = data[i + 3];
            if (a < 64) continue;
            int lo = Math.Min(data[i], Math.Min(data[i + 1], data[i + 2]));
            int hi = Math.Max(data[i], Math.Max(data[i + 1], data[i + 2]));
            light &= lo * 5 >= a * 4;
            dark &= hi * 5 <= a;
            if ((!light && !dark) || (hi - lo) * 8 > a) return false;
        }
        return true;
    }

    internal ImageSource? PreviewIcon(Color ink, bool monochrome)
    {
        if (Icon is not WriteableBitmap src) return Icon;
        if (monochrome && _template is { } cached && cached.Source == src && cached.Ink == ink) return cached.Bitmap;
        int w = src.PixelWidth, h = src.PixelHeight;
        byte[] data = src.PixelBuffer.ToArray();
        bool keepColor = !monochrome && !IsPlainGlyph(data);
        int At(int x, int y) => 4 * (x + y * w);
        int dx = w / 16, dy = h / 16;
        var edges = new List<int>();
        for (int i = 1; i <= 3; ++i)
        {
            edges.Add(At(w * i / 4, dy));
            edges.Add(At(w * i / 4, h - 1 - dy));
            edges.Add(At(dx, h * i / 4));
            edges.Add(At(w - 1 - dx, h * i / 4));
        }
        int Distance(int p, int bg)
        {
            int d = 0;
            for (int k = 0; k < 3; ++k)
                d = Math.Max(d, Math.Abs(data[p + k] - (data[bg + k] * data[p + 3] + 127) / 255));
            return d;
        }
        int tile = edges.FirstOrDefault(bg => data[bg + 3] >= 250 &&
            edges.Count(p => data[p + 3] >= 232 && Distance(p, bg) < 40) >= 9, -1);
        int White(int p) => Math.Min(data[p], Math.Min(data[p + 1], data[p + 2]));
        int light = 0, other = 0;
        for (int p = 0; p < data.Length; p += 4)
        {
            if (data[p + 3] < 192) continue;
            if (White(p) * 10 > 9 * data[p + 3]) ++light;
            else ++other;
        }
        bool cut = tile < 0 && light > 0 && other > light / 3;
        WriteableBitmap? Make(bool separate)
        {
            int l = w, t = h, r = -1, b = -1, visible = 0;
            byte[] alpha = new byte[w * h];
            for (int y = 0; y < h; ++y)
            {
                for (int x = 0; x < w; ++x)
                {
                    int p = At(x, y), a = data[p + 3];
                    if (separate && tile >= 0) a = Math.Clamp((Distance(p, tile) - 32) * 5 / 4, 0, a);
                    else if (separate && cut) a -= White(p) * 4 / 5;
                    alpha[p / 4] = (byte)a;
                    if (a < 64) continue;
                    ++visible;
                    l = Math.Min(l, x); r = Math.Max(r, x);
                    t = Math.Min(t, y); b = Math.Max(b, y);
                }
            }
            if (visible == 0 || (separate && visible * 16 < w * h)) return null;
            var result = new WriteableBitmap(r - l + 1, b - t + 1);
            byte[] bytes = new byte[(r - l + 1) * (b - t + 1) * 4];
            int pos = 0;
            for (int y = t; y <= b; ++y)
            {
                if (keepColor)
                {
                    int length = (r - l + 1) * 4;
                    Buffer.BlockCopy(data, At(l, y), bytes, pos, length);
                    pos += length;
                    continue;
                }
                for (int x = l; x <= r; ++x)
                {
                    int a = alpha[y * w + x] * ink.A / 255;
                    bytes[pos++] = (byte)(ink.B * a / 255);
                    bytes[pos++] = (byte)(ink.G * a / 255);
                    bytes[pos++] = (byte)(ink.R * a / 255);
                    bytes[pos++] = (byte)a;
                }
            }
            using (var stream = result.PixelBuffer.AsStream()) stream.Write(bytes);
            result.Invalidate();
            return result;
        }
        var bitmap = (!keepColor && (tile >= 0 || cut) ? Make(true) : null) ?? Make(false);
        if (bitmap != null && !keepColor) _template = (src, ink, bitmap);
        return bitmap;
    }
    public string UpName { get; }
    public string DownName { get; }
    public string RemoveName { get; }
    public bool CanUp { get; private set { if (field != value) { field = value; Raise(nameof(CanUp)); } } }
    public bool CanDown { get; private set { if (field != value) { field = value; Raise(nameof(CanDown)); } } }

    internal void SetPosition(int index, int count)
    {
        CanUp = index > 0;
        CanDown = index < count - 1;
    }

    public void MoveUp() => _owner.MoveMenuBarApp(this, -1);
    public void MoveDown() => _owner.MoveMenuBarApp(this, 1);
    public void Remove() => _owner.RemoveMenuBarApp(this);
}

// The menu bar's page (native/core/ui/menu_bar.h): on, its look (menuBarStyle) and its titles at the left
// (menuBarItems), with a strip over a wallpaper that shows it as it will look. Its right-hand entries are
// switched on their features' pages, under “Show on the taskbar” (MenuBarToggles); weather, Bluetooth,
// battery and network are always on it.
public sealed partial class MainWindow
{
    private readonly ObservableCollection<MenuBarAppVm> _menuBarApps = [];
    private static readonly string[] MenuBarLeftButtons = ["settings", "files"]; // after Atrium, at the left

    // The page's and the inspector's controls are the user controls'; their events come here.
    private void InitMenuBarPage()
    {
        MainMenuBar.AddAppsButton.Click += OnAddMenuBarApps;
        MainMenuBar.MenuBarAppList.ItemsSource = _menuBarApps;
        MainMenuBar.MenuBarAppsDragCompleted += OnMenuBarAppsDragCompleted;
        SideMenuBar.MenuBarSwitch.Toggled += OnMenuBarToggled;
        SideMenuBar.MenuBarMonochrome.Toggled += (_, _) =>
        {
            if (_loading) return;
            Set(x => x.MenuBarMonochrome = SideMenuBar.MenuBarMonochrome.IsOn);
            RefreshMenuBarPreview();
        };
        foreach (var style in new[] { SideMenuBar.MenuBarLight, SideMenuBar.MenuBarDark, SideMenuBar.MenuBarTransparent, SideMenuBar.MenuBarSystem })
            style.Checked += OnMenuBarStyleChecked;
        foreach (var tile in SideMenuBar.MenuBarItemTiles.Children.OfType<ToggleTile>()
            .Concat(SideMenuBar.MenuBarMonitorTiles.Children.OfType<ToggleTile>()))
        {
            tile.Toggled += OnMenuBarItemToggled;
        }
    }

    private void LoadMenuBarPage()
    {
        if (!_menuBarApps.Select(vm => vm.App).SequenceEqual(CurrentSettings.MenuBarApps))
        {
            _menuBarApps.Clear();
            foreach (var app in CurrentSettings.MenuBarApps)
            {
                var vm = new MenuBarAppVm(this, app);
                _menuBarApps.Add(vm);
                _ = LoadMenuBarIconAsync(vm);
            }
        }
        RefreshMenuBarApps();
        SideMenuBar.MenuBarSwitch.IsOn = CurrentSettings.MenuBar;
        SideMenuBar.MenuBarMonochrome.IsOn = CurrentSettings.MenuBarMonochrome;
        (CurrentSettings.MenuBarStyle switch
        {
            "dark" => SideMenuBar.MenuBarDark,
            "transparent" => SideMenuBar.MenuBarTransparent,
            "system" => SideMenuBar.MenuBarSystem,
            _ => SideMenuBar.MenuBarLight,
        }).IsChecked = true;
        foreach (var tile in SideMenuBar.MenuBarItemTiles.Children.OfType<ToggleTile>()
            .Concat(SideMenuBar.MenuBarMonitorTiles.Children.OfType<ToggleTile>())
            .Concat(MenuBarFeatureToggles()))
        {
            if (tile.Tag is string id) tile.IsOn = CurrentSettings.MenuBarItems.Contains(id);
        }
        RefreshMenuBarPreview();
    }

    private async Task LoadMenuBarIconAsync(MenuBarAppVm vm)
    {
        await LoadRowIconAsync(vm);
        if (_session.Closed) return;
        RefreshMenuBarPreview(); // the strip shows it too
    }

    private void RefreshMenuBarApps()
    {
        for (int i = 0; i < _menuBarApps.Count; i++)
            _menuBarApps[i].SetPosition(i, _menuBarApps.Count);
        bool empty = _menuBarApps.Count == 0;
        MainMenuBar.MenuBarAppsEmpty.Visibility = empty ? Visibility.Visible : Visibility.Collapsed;
        MainMenuBar.MenuBarAppList.Visibility = empty ? Visibility.Collapsed : Visibility.Visible;
        MainMenuBar.MenuBarAppCount.Text = $"{_menuBarApps.Count} / {BarSettings.MaxMenuBarApps}";
    }

    private void SyncMenuBarApps()
    {
        CurrentSettings.MenuBarApps = [.. _menuBarApps.Select(vm => vm.App)];
        RefreshMenuBarApps();
        RefreshMenuBarPreview();
        Changed();
    }

    internal void MoveMenuBarApp(MenuBarAppVm vm, int delta)
    {
        int index = _menuBarApps.IndexOf(vm), to = index + delta;
        if (index < 0 || to < 0 || to >= _menuBarApps.Count) return;
        _menuBarApps.Move(index, to);
        SyncMenuBarApps();
        FocusRowButton(MainMenuBar.MenuBarAppList, vm, delta < 0 ? "up" : "down");
    }

    internal void RemoveMenuBarApp(MenuBarAppVm vm)
    {
        int index = _menuBarApps.IndexOf(vm);
        if (index < 0) return;
        _menuBarApps.RemoveAt(index);
        SyncMenuBarApps();
        if (_menuBarApps.Count > 0)
            FocusRowButton(MainMenuBar.MenuBarAppList, _menuBarApps[Math.Min(index, _menuBarApps.Count - 1)], "remove");
    }

    private void OnMenuBarAppsDragCompleted(ListViewBase sender, DragItemsCompletedEventArgs args)
    {
        var order = _menuBarApps.Select(v => v.App).ToList();
        if (order.SequenceEqual(CurrentSettings.MenuBarApps)) return;
        SyncMenuBarApps();
    }

    internal static bool SamePinnedAppIdentity(PinnedApp a, PinnedApp b) =>
        string.Equals(a.Path, b.Path, StringComparison.OrdinalIgnoreCase) &&
        string.Equals(a.Aumid, b.Aumid, StringComparison.OrdinalIgnoreCase) &&
        string.Equals(a.Args, b.Args, StringComparison.OrdinalIgnoreCase);

    // Chosen in Launchpad, as apps are chosen for its categories; each once, at most MaxMenuBarApps.
    private async void OnAddMenuBarApps(object sender, RoutedEventArgs e)
    {
        var button = (Button)sender;
        button.IsEnabled = false;
        List<PickedApp>? picked;
        try { picked = await _client.PickAppsAsync("menubar"); }
        finally { if (!_session.Closed) button.IsEnabled = true; }
        if (_session.Closed) return;
        bool added = false;
        foreach (var app in picked ?? [])
        {
            if (_menuBarApps.Count >= BarSettings.MaxMenuBarApps) break;
            var pin = app.Pin;
            if (_menuBarApps.Any(vm => SamePinnedAppIdentity(vm.App, pin))) continue;
            var vm = new MenuBarAppVm(this, pin);
            _menuBarApps.Add(vm);
            _ = LoadMenuBarIconAsync(vm);
            added = true;
        }
        if (added) SyncMenuBarApps();
    }

    // A feature's own “Show on the menu bar”, right under its “Show on the taskbar”: the tray, the input
    // method, the status and the time (MainWindow.xaml), now playing and Spotlight (MainWindow.Extras.cs).
    private ToggleTile MenuBarToggle(string id)
    {
        var tile = new ToggleTile
        {
            Title = Loc.T("Show on the menu bar"),
            SwitchName = Loc.T("Show on the menu bar"),
            Flat = true,
            Tag = id,
        };
        tile.Toggled += OnMenuBarItemToggled;
        return tile;
    }

    private IEnumerable<ToggleTile> MenuBarFeatureToggles() =>
        new[] { TrayMenuBarSwitch, ImeMenuBarSwitch, StatusMenuBarSwitch, ClockMenuBarSwitch, _npMenuBarSwitch, _spMenuBarSwitch }.OfType<ToggleTile>();

    private void OnMenuBarToggled(object s, RoutedEventArgs e) => Set(x => x.MenuBar = SideMenuBar.MenuBarSwitch.IsOn);

    private void OnMenuBarStyleChecked(object s, RoutedEventArgs e)
    {
        if (s is RadioButton { Tag: string t }) Set(x => x.MenuBarStyle = t);
        RefreshMenuBarPreview();
    }

    // On: the entry joins at its own place (the order is the menu bar's, not the order of the clicks).
    internal void OnMenuBarItemToggled(object s, RoutedEventArgs e)
    {
        if (_loading || s is not ToggleTile { Tag: string id } tile) return;
        Set(x =>
        {
            var shown = new HashSet<string>(x.MenuBarItems);
            if (tile.IsOn) shown.Add(id); else shown.Remove(id);
            x.MenuBarItems = [.. BarSettings.MenuBarItemIds.Where(shown.Contains)];
        });
        RefreshMenuBarPreview();
    }

    private static Icon MenuBarIcon(string id) => id switch
    {
        "bluetooth" => Icon.Bluetooth,
        "spotlight" => Icon.Search,
        _ => Icon.ChevronDown,
    };

    // The menu bar as MenuBar::Layout and PaintEntry draw it (DESIGN.md §11): contents two item paddings
    // apart, marks in the 16 icon box (the battery in the 24 wide one), Body text on one baseline.
    private void RefreshMenuBarPreview()
    {
        if (ContinuousCorners.Original(MainMenuBar.MenuBarStage) is not ImageBrush) MainMenuBar.MenuBarStage.Background = PhotoBrush();
        string style = CurrentSettings.MenuBarStyle;
        if (style == "system") style = SystemUsesLight() ? "light" : "dark";
        bool light = style == "light";
        MainMenuBar.MenuBarPreviewStrip.Background = new SolidColorBrush(style switch
        {
            "light" => PanelInk.WithAlpha(Design.ColorAcrylic.Light, 0xB8 / 255.0),
            "dark" => PanelInk.WithAlpha(Design.ColorAcrylic.Dark, 0x99 / 255.0),
            _ => Colors.Transparent,
        });
        var ink = MenuBarInk(light, Design.InkText);
        MainMenuBar.MenuBarPreviewLeft.Children.Clear();
        if (CurrentSettings.MenuBarItems.Contains("atrium"))
            MainMenuBar.MenuBarPreviewLeft.Children.Add(MenuBarText("Atrium", ink, "TitleFont"));
        foreach (string id in MenuBarLeftButtons.Where(CurrentSettings.MenuBarItems.Contains))
            MainMenuBar.MenuBarPreviewLeft.Children.Add(MenuBarText(Loc.T(id == "settings" ? "Settings" : "Files"), ink));
        MainMenuBar.MenuBarPreviewRight.Children.Clear();
        foreach (var vm in _menuBarApps.Where(v => v.Icon != null)) // the kept apps, left of the entries
        {
            MainMenuBar.MenuBarPreviewRight.Children.Add(new Image
            {
                Source = vm.PreviewIcon(ink, CurrentSettings.MenuBarMonochrome),
                Height = Design.IconSmCircle,
                MaxWidth = Design.IconWideWidth,
                VerticalAlignment = VerticalAlignment.Center,
            });
        }
        foreach (string id in CurrentSettings.MenuBarItems.Where(id => id is not ("atrium" or "settings" or "files")))
        {
            if (id != "spotlight" || CurrentSettings.Spotlight)
                MainMenuBar.MenuBarPreviewRight.Children.Add(MenuBarEntry(id, light));
        }
    }

    // Windows' taskbar and Start in light mode, as the menu bar's system style follows.
    private static bool SystemUsesLight() =>
        Microsoft.Win32.Registry.GetValue(@"HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize", "SystemUsesLightTheme", 1)
            is not int v || v != 0;

    // An ink of the menu bar (Theme::For): dark ink on the light look, light ink otherwise.
    private static Color MenuBarInk(bool light, (double Light, double Dark) alpha) =>
        PanelInk.WithAlpha(light ? Design.ColorInk.Light : Design.ColorInk.Dark, light ? alpha.Dark : alpha.Light);

    // Body text, Demibold (MiSans 450), its cap height on the bar's datum line (MenuBar::kTextShift).
    private static TextBlock MenuBarText(string text, Color ink, string font = "EmphasisFont") => new()
    {
        Text = text,
        FontSize = Design.TypeBody,
        FontFamily = (FontFamily)Application.Current.Resources[font],
        Foreground = new SolidColorBrush(ink),
        VerticalAlignment = VerticalAlignment.Center,
        RenderTransform = new TranslateTransform { Y = Design.TypeBody * (Design.FontCap - Design.FontAscent + Design.FontDescent) / 2 },
    };

    // A mark centred on the datum line, as wide as its ink (MenuBar::PaintEntry): the entries' gaps are what shows.
    private static Grid IconBox(FrameworkElement mark, double width)
    {
        mark.HorizontalAlignment = HorizontalAlignment.Center;
        mark.VerticalAlignment = VerticalAlignment.Center;
        return new Grid { Width = width, Height = Design.IconSmBox, VerticalAlignment = VerticalAlignment.Center, Children = { mark } };
    }

    // The network speed's arrow (Canvas::Arrow): as tall as the capitals, in the small icons' stroke.
    private static Microsoft.UI.Xaml.Shapes.Path Arrow(bool down, Color ink) => ArrowGlyph.Create(Design.TypeBody, down, ink);

    private static FrameworkElement MenuBarEntry(string id, bool light)
    {
        var ink = MenuBarInk(light, Design.InkText);
        var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = Design.MenuBarPairGap, VerticalAlignment = VerticalAlignment.Center };
        switch (id)
        {
            case "netspeed": // down, then up, in one line
                row.Spacing = Design.MenuBarGroupGap;
                foreach (var (down, value) in new[] { (true, "1.8 MB/s"), (false, "12.4 KB/s") })
                {
                    var pair = new StackPanel { Orientation = Orientation.Horizontal, Spacing = Design.MenuBarPairGap };
                    pair.Children.Add(IconBox(Arrow(down, ink), ArrowGlyph.Width(Design.TypeBody)));
                    pair.Children.Add(MenuBarText(value, ink));
                    row.Children.Add(pair);
                }
                return row;
            case "sysmon": // each name in the secondary ink
                row.Spacing = Design.MenuBarGroupGap;
                foreach (var (name, value) in new[] { ("CPU", "12%"), ("GPU", "8%"), ("RAM", "45%") })
                {
                    var pair = new StackPanel { Orientation = Orientation.Horizontal, Spacing = Design.MenuBarPairGap };
                    pair.Children.Add(MenuBarText(name, MenuBarInk(light, Design.InkSubtext)));
                    pair.Children.Add(MenuBarText(value, ink));
                    row.Children.Add(pair);
                }
                return row;
            case "ime": // 中 fills the square keyline; every letter shares its em, the entry as wide as the widest (가)
                double em = Design.IconSmSquare / 0.92;
                var ime = new Microsoft.UI.Xaml.Shapes.Path
                {
                    Data = (Geometry)XamlBindingHelper.ConvertValue(typeof(Geometry), "F1 " + ImeGlyphData.PathFor("中")),
                    Fill = new SolidColorBrush(ink),
                    RenderTransform = new ScaleTransform { ScaleX = em, ScaleY = em },
                };
                double imeW = 0.834 * em; // 가, the widest letter
                var imeBox = new Canvas { Width = imeW, Height = Design.IconSmBox, VerticalAlignment = VerticalAlignment.Center, Children = { ime } };
                Canvas.SetLeft(ime, imeW / 2);
                Canvas.SetTop(ime, Design.IconSmBox / 2);
                return imeBox;
            case "clock": return MenuBarText(DateTime.Now.ToString(Loc.English ? "ddd MMM d  h:mm tt" : "M月d日 ddd  HH:mm", Loc.DateCulture), ink);
            case "weather":
                row.Children.Add(IconBox(SunGlyph(Design.IconSmCircle / 0.86, ink), Design.IconSmCircle)); // the rays span 0.86 of the sun's box
                row.Children.Add(MenuBarText("23°", ink));
                return row;
            case "battery":
                var (fill, charging, _) = BarFace.Battery();
                var battery = new BatteryGlyph();
                battery.Update(Design.IconWideWidth, ink, (int)Math.Round(fill * 100), charging);
                row.Children.Add(MenuBarText($"{(int)Math.Round(fill * 100)}%", ink));
                row.Children.Add(IconBox(battery, Design.IconWideWidth));
                return row;
            case "network": // the fan as tall as the landscape keyline
                double fanW = 1.33 * Design.IconSmShort;
                var fan = new WifiFan { Width = fanW, Height = Design.IconSmBox };
                fan.Update(fanW / 2, Design.IconSmBox / 2 - 0.01425 * Design.IconSmShort, Design.IconSmShort, 3, ink, MenuBarInk(light, Design.InkTrack));
                return IconBox(fan, fanW);
            case "control": return IconBox(new ControlGlyph(ink), Design.IconSmLive);
            case "nowplaying": // the five bars, at rest: sparse, so they fill the live area (MenuBar::PaintEntry)
                const double Bar = 1.75, Gap = (Design.IconSmLive - 5 * Bar) / 4;
                var bars = new StackPanel { Orientation = Orientation.Horizontal, Spacing = Gap };
                foreach (double h in new[] { 0.58, 0.86, 1.0, 0.80, 0.52 })
                {
                    bars.Children.Add(new Border
                    {
                        Width = Bar,
                        Height = Design.IconSmLive * h,
                        CornerRadius = new CornerRadius(Bar / 2),
                        Background = new SolidColorBrush(ink),
                        VerticalAlignment = VerticalAlignment.Center,
                    });
                }
                return IconBox(bars, Design.IconSmLive);
            default: // the icon at the small size, as wide as its ink and centred on it (MenuBar's PaintIcon)
                var icon = MenuBarIcon(id);
                var (l, t, r, b) = Icons.Ink(icon, IconSize.Sm);
                double half = 12 * Icons.Scale(IconSize.Sm);
                var mark = Icons.Create(icon, IconSize.Sm, new SolidColorBrush(ink));
                Canvas.SetLeft(mark, -l - half);
                Canvas.SetTop(mark, Design.IconSmBox / 2 - (t + b) / 2 - half);
                return new Canvas { Width = r - l, Height = Design.IconSmBox, VerticalAlignment = VerticalAlignment.Center, Children = { mark } };
        }
    }

    // The weather's sun in the ink (PaintWeatherSymbol over the menu bar): a disc and eight rays, `s` wide.
    private static Canvas SunGlyph(double s, Color ink)
    {
        var sun = new Canvas { Width = s, Height = s, VerticalAlignment = VerticalAlignment.Center, IsHitTestVisible = false };
        var brush = new SolidColorBrush(ink);
        double c = s / 2, r = 0.2 * s;
        var disc = new Microsoft.UI.Xaml.Shapes.Ellipse { Width = 2 * r, Height = 2 * r, Fill = brush };
        Canvas.SetLeft(disc, c - r);
        Canvas.SetTop(disc, c - r);
        sun.Children.Add(disc);
        for (int i = 0; i < 8; i++)
        {
            double a = i * Math.PI / 4;
            sun.Children.Add(new Microsoft.UI.Xaml.Shapes.Line
            {
                X1 = c + Math.Cos(a) * 0.31 * s,
                Y1 = c + Math.Sin(a) * 0.31 * s,
                X2 = c + Math.Cos(a) * 0.43 * s,
                Y2 = c + Math.Sin(a) * 0.43 * s,
                Stroke = brush,
                StrokeThickness = Math.Max(1, 0.075 * s),
                StrokeStartLineCap = PenLineCap.Round,
                StrokeEndLineCap = PenLineCap.Round,
            });
        }
        return sun;
    }
}
