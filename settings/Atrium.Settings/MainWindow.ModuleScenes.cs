using System.Numerics;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;
using Windows.Foundation;
using Path = Microsoft.UI.Xaml.Shapes.Path;

namespace Atrium.Settings;

public sealed partial class MainWindow
{
    // ---- The start menu: the panel and its capsule, from the bar's left end ----

    private sealed class StartScene : ModuleScene
    {
        private static readonly int[] Cols = [7, 9, 11, 13], Rows = [3, 4, 5, 6]; // StartLayout::kStartGrids
        // The cells follow the icons' size (startIcon), as in the menu (kStartIcons).
        private static readonly double[] CellW = [64, 72, 96, 112], CellH = [80, 88, 104, 112], IconPx = [32, 40, 48, 64];
        private static readonly double[] LabelPx = [Design.TypeFootnote, Design.TypeFootnote, Design.TypeBody, Design.TypeHeadline];
        private const double GridTop = 88, GridPad = Design.SpaceXl, Foot = Design.RowM, Gap = Design.PopupGapToBar;
        private const double SearchX = Design.SpaceXl, SearchTop = 20, SearchH = Design.ControlFieldHeight, AllW = 108;
        // Its tiles, drawn here: a name, a symbol, a colour.
        private static readonly (string Name, Icon Icon, uint Top, uint Bottom)[] Apps =
        [
            ("File Explorer", Icon.Folder, 0xFFD66B, 0xF2A922), ("Browser", Icon.World, 0x5AC8FA, 0x0A84FF), ("Mail", Icon.Mail, 0x6AAEFF, 0x2D6BEA),
            ("Calendar", Icon.Calendar, 0xFF7A70, 0xE5383B), ("Photos", Icon.Photo, 0xFFB86B, 0xF0623A), ("Music", Icon.Music, 0xFF6F91, 0xE0245E),
            ("Settings", Icon.Settings, 0xA7AFBC, 0x67707D), ("Notepad", Icon.Note, 0x7DD3C0, 0x2BA58C), ("Calculator", Icon.Calculator, 0x8E9AAF, 0x4A5568),
            ("Maps", Icon.MapPin, 0x7CDB8A, 0x30B158), ("Camera", Icon.Camera, 0x9DA6B5, 0x515A68), ("Clock", Icon.Clock, 0xB39DFF, 0x6E56CF),
        ];

        private readonly PanelInk _panel = new(), _shelf = new();
        private readonly FrameworkElement _search, _sync, _all, _dots;
        private readonly Grid[] _icons;
        private readonly TextBlock[] _names;
        private readonly double[] _x, _y;
        private bool _placed;
        private double _staged = double.MaxValue;
        // The panel's size, springing (kResize) to the chosen one; the icons' size picks the cells.
        private int _size = -1, _icon = -1;
        private double _pw, _pv, _mh, _mv;
        // Where it opens: on the bar's left end, or in the middle (startCentered).
        private bool _centered, _wantCentered;
        // The capsule.
        private readonly Ellipse _avatar;
        private readonly TextBlock _initial, _user;
        private readonly Rectangle _divider = new() { IsHitTestVisible = false };
        private readonly Shelf[] _buttons;
        private double _dividerA, _dividerX;

        // A round button of the capsule; Right: from the capsule's right end to its own (gliding).
        private sealed class Shelf
        {
            public required string Id;
            public required FrameworkElement Mark;
            public TextBlock? Label;
            public double Right, Alpha, Width;
            public bool On, Placed;
        }

        private sealed record Frame(double Left, double Bottom, double PanelW, double MainH, double Scale);

        public StartScene(MainWindow m) : base(m, m.StartStage, m.StartCanvas)
        {
            _search = SceneKit.Field(_panel, placeholder: Loc.T("Search apps and folders"), focused: true, caret: true);
            _sync = SceneKit.IconButton(_panel, Icon.Refresh, Design.ControlIconButtonStandard, KitStyle.Tinted);
            _all = SceneKit.Button(_panel, Loc.T("All apps"), Icon.ListDetails, KitStyle.Tinted);
            _dots = SceneKit.PageDots(_panel, 3, 0);
            foreach (var e in new UIElement[] { _search, _sync, _all, _dots })
            {
                Marks.Children.Add(e);
            }
            _icons = new Grid[Apps.Length];
            _names = new TextBlock[Apps.Length];
            _x = new double[Apps.Length];
            _y = new double[Apps.Length];
            for (int i = 0; i < Apps.Length; i++)
            {
                _icons[i] = DrawnIcon(Apps[i].Icon, Apps[i].Top, Apps[i].Bottom);
                _names[i] = Words(Design.TypeFootnote, _panel.Text, false, TextAlignment.Center, true);
                _names[i].Text = Loc.T(Apps[i].Name);
                Marks.Children.Add(_icons[i]);
                Marks.Children.Add(_names[i]);
            }
            _avatar = new() { Fill = _shelf.Accent, IsHitTestVisible = false };
            _initial = Words(Design.TypeBody, _shelf.AccentText, true, TextAlignment.Center);
            _user = Words(Design.TypeBody, _shelf.Text, true);
            _user.Text = Loc.T("User");
            _initial.Text = Loc.T("U");
            _divider.Fill = _shelf.Divider;
            foreach (var e in new UIElement[] { _avatar, _initial, _user, _divider })
            {
                Marks.Children.Add(e);
            }
            _buttons =
            [
                new Shelf { Id = "power", Mark = SceneKit.IconButton(_shelf, Icon.Power, Design.ControlIconButtonStandard, KitStyle.Plain) },
                new Shelf { Id = "tray", Mark = SceneKit.IconButton(_shelf, Icon.ChevronUp, Design.ControlIconButtonStandard, KitStyle.Plain) },
                new Shelf { Id = "battery", Mark = new BatteryGlyph(), Label = Words(Design.TypeFootnote, _shelf.Sub) },
                new Shelf { Id = "volume", Mark = SceneKit.IconButton(_shelf, Icon.Volume2, Design.ControlIconButtonStandard, KitStyle.Plain) },
                new Shelf { Id = "network", Mark = new WifiFan() },
            ];
            foreach (var b in _buttons)
            {
                Marks.Children.Add(b.Mark);
                if (b.Label is not null)
                {
                    Marks.Children.Add(b.Label);
                }
            }
        }

        private static Size Panel(int size, int icon) => new(Cols[size] * CellW[icon] + 2 * GridPad, GridTop + Rows[size] * CellH[icon] + Foot);

        private int Chosen => M.CurrentSettings.StartSize switch { "small" => 0, "large" => 2, "xlarge" => 3, _ => 1 };
        private int ChosenIcon => M.CurrentSettings.StartIcon switch { "small" => 0, "large" => 2, "xlarge" => 3, _ => 1 };
        protected override bool IsOpen => true;
        protected override MaterialSurface Surface => MaterialSurface.Start;
        // The scene keeps one scale whichever size is chosen, that of the large menu (large grid,
        // large icons): the bar stays put and the menu grows or shrinks beside it. A larger menu is
        // drawn smaller as a whole (MenuScale) to stay in the stage.
        protected override Size PopupSize => new(Panel(2, 2).Width, Panel(2, 2).Height + Gap + BarHeight);
        protected override Vector2 Anchor => new((float)(Bar!.StartX >= 0 ? Bar.StartX + Bar.P / 2 : Bar.BarX + Bar.P / 2), (float)PopupBottom);

        // The menu's own scale (stage DIP per menu DIP): the scene's, less where the panel would not fit.
        private double MenuScale => S * Math.Min(1, Math.Min((W - 32) / Math.Max(1, _pw * S), (PopupBottom - 8) / Math.Max(1, (_mh + Gap + BarHeight) * S)));

        // On the bar's left end or in the middle of the screen, as in PopupRect; keep the panel inside the stage.
        private double MenuLeft
        {
            get
            {
                double w = _pw * MenuScale, left = _centered ? (W - w) / 2 : Bar!.BarX;
                return Math.Clamp(left, 16, Math.Max(16, W - 16 - w));
            }
        }

        protected override void Entered()
        {
            _size = Chosen;
            _icon = ChosenIcon;
            (_pw, _mh) = (Panel(_size, _icon).Width, Panel(_size, _icon).Height);
            _pv = _mv = 0;
            _centered = _wantCentered = M.CurrentSettings.StartCentered;
            _placed = false;
            foreach (var b in _buttons) b.Placed = false;
            _dividerA = -1;
            _staged = double.MaxValue; // the tiles come in with the menu
        }

        protected override void PoppedIn() => _staged = Now;

        // The size chosen: the panel springs there (Step); before the glass is first shown, it is there at once.
        protected override void Refreshed()
        {
            if (!HasFrame) Entered();
            _size = Chosen;
            _icon = ChosenIcon;
            // Moved to the middle or back: it closes and opens there again, out of the start button.
            if (_wantCentered != M.CurrentSettings.StartCentered)
            {
                _wantCentered = M.CurrentSettings.StartCentered;
                Replay(() => _centered = _wantCentered);
            }
        }

        protected override bool Step(double dt)
        {
            var target = Panel(_size, _icon);
            if (_pw == target.Width && _mh == target.Height && _pv == 0 && _mv == 0) return false;
            ResizeSpring.Step(ref _pw, ref _pv, target.Width, dt / 1000);
            ResizeSpring.Step(ref _mh, ref _mv, target.Height, dt / 1000);
            if (Math.Abs(_pw - target.Width) < 0.25 && Math.Abs(_mh - target.Height) < 0.25 && Math.Abs(_pv) < 2 && Math.Abs(_mv) < 2)
            {
                (_pw, _mh) = (target.Width, target.Height);
                _pv = _mv = 0;
            }
            return true;
        }

        protected override (GlassTile[] Tiles, object State) Pieces()
        {
            double left = MenuLeft, bottom = PopupBottom, bh = BarHeight, k = MenuScale;
            return (new[]
            {
                new GlassTile(left, bottom - (_mh + Gap + bh) * k, _pw * k, _mh * k, Radius * k),
                new GlassTile(left, bottom - bh * k, _pw * k, bh * k, bh * k / 2),
            }, new Frame(left, bottom, _pw, _mh, k));
        }

        protected override void Ink(int piece, bool dark) => (piece == 0 ? _panel : _shelf).Set(dark);

        protected override bool Arrange(object state, double dt)
        {
            var f = (Frame)state;
            PlaceMarks(f.Left, f.Bottom, f.Scale);
            double bh = BarHeight, top = -(f.MainH + Gap + bh), w = f.PanelW;
            bool moving = false;

            // Search (PaintSearch), and the way to all the apps beside it.
            double allL = w - SearchX - AllW, allTop = SearchTop + (SearchH - Design.ControlButtonHeight) / 2;
            const double SyncD = Design.ControlIconButtonStandard;
            double syncL = allL - Design.SpaceS - SyncD, syncTop = SearchTop + (SearchH - SyncD) / 2;
            Put(_search, SearchX, top + SearchTop, Math.Max(0, syncL - Design.SpaceS - SearchX), SearchH);
            Put(_sync, syncL, top + syncTop, SyncD, SyncD);
            Put(_all, allL, top + allTop, AllW, Design.ControlButtonHeight);

            // The tiles (PaintTiles): their cells for the chosen sizes, gliding there.
            int cols = Cols[_size];
            double cw = CellW[_icon], ch = CellH[_icon], ip = IconPx[_icon], labelPx = LabelPx[_icon];
            double gridX = (w - cols * cw) / 2;
            bool hideLabels = M.CurrentSettings.StartHideLabels;
            for (int i = 0; i < Apps.Length; i++)
            {
                double hx = gridX + i % cols * cw, hy = GridTop + i / cols * ch;
                if (!_placed) (_x[i], _y[i]) = (hx, hy);
                _x[i] = Approach(_x[i], hx, dt, 16);
                _y[i] = Approach(_y[i], hy, dt, 16);
                if (Math.Abs(_x[i] - hx) < 0.3) _x[i] = hx; else moving = true;
                if (Math.Abs(_y[i] - hy) < 0.3) _y[i] = hy; else moving = true;
                // In one after another (kStageMs 260, kStaggerMs 12), rising 10 DIP.
                double e = Motion.EaseOut((Now - _staged - 12 * Math.Min(i, 18)) / 260);
                if (e < 1) moving = true;
                double x = _x[i], y = top + _y[i] + 10 * (1 - e);
                Put(_icons[i], x + cw / 2 - ip / 2, hideLabels ? y + (ch - ip) / 2 : y + 8, ip, ip);
                _icons[i].Opacity = e;
                _names[i].FontSize = labelPx;
                _names[i].Visibility = hideLabels ? Visibility.Collapsed : Visibility.Visible;
                if (!hideLabels)
                {
                    Box(_names[i], x + 2, y + 8 + ip + 4, cw - 4, 38);
                    _names[i].Opacity = e;
                }
            }
            double dotsW = SceneKit.PageDotsWidth(3);
            Put(_dots, (w - dotsW) / 2, top + f.MainH - 26 - Design.ControlDotsSize / 2, dotsW, Design.ControlDotsSize);
            _placed = true;
            moving |= ArrangeShelf(w, bh, dt);
            return moving;
        }

        // The capsule (PaintShelf): the account on the left; from the right, power, the tray (startTray),
        // battery, volume and network (startStatus), round buttons concentric with the capsule.
        private bool ArrangeShelf(double w, double barH, double dt)
        {
            const double BtnD = Design.ControlIconButtonStandard;
            double bh = Math.Min(44, barH - 12), edge = (barH - bh) / 2, cy = -barH / 2;
            var s = M.CurrentSettings;
            var look = StatusLook.Current();
            bool moving = false;
            double r = edge, dividerAt = -1;
            foreach (var b in _buttons)
            {
                b.On = b.Id switch
                {
                    "tray" => s.StartTray,
                    "battery" => s.StartStatus && look.Battery,
                    "volume" or "network" => s.StartStatus,
                    _ => true,
                };
                if (b.Id == "battery" && look.Battery)
                {
                    string label = $"{look.Percent}%";
                    b.Label!.Text = label;
                    b.Width = 12 + 20 + 4 + TextWidth(label, Design.TypeFootnote) + 4 + 12;
                }
                else
                {
                    b.Width = BtnD;
                }

                if (b.Id == "tray" && b.On)
                {
                    dividerAt = r + 4;
                    r += 8;
                }
                double target = r;
                if (b.On) r += b.Width + Design.SpaceXs;
                if (!b.Placed) (b.Right, b.Alpha, b.Placed) = (target, b.On ? 1 : 0, true);
                if (b.On) b.Right = Approach(b.Right, target, dt, 16);
                b.Alpha = Approach(b.Alpha, b.On ? 1 : 0, dt, b.On ? 20 : 11);
                if (Math.Abs(b.Right - target) < 0.3) b.Right = target; else if (b.On) moving = true;
                if (Math.Abs(b.Alpha - (b.On ? 1 : 0)) < 0.01) b.Alpha = b.On ? 1 : 0; else moving = true;

                double left = w - b.Right - b.Width;
                b.Mark.Opacity = b.Alpha;
                b.Mark.Visibility = b.Alpha > 0.005 ? Visibility.Visible : Visibility.Collapsed;
                if (b.Mark is WifiFan fan)
                {
                    var on = _shelf.Text.Color;
                    fan.Update(left + BtnD / 2, cy, 12, 3, on, _shelf.Track.Color);
                }
                else if (b.Mark is BatteryGlyph battery)
                {
                    battery.Update(Design.IconWideWidth, _shelf.Text.Color, look.Percent, look.Charging);
                    Canvas.SetLeft(battery, left + 10 + (24 - battery.Width) / 2);
                    Canvas.SetTop(battery, cy - battery.Height / 2);
                }
                else
                {
                    Put(b.Mark, left, cy - BtnD / 2, BtnD, BtnD);
                }

                if (b.Label is not null)
                {
                    b.Label.Opacity = b.Alpha;
                    b.Label.Visibility = b.Mark.Visibility;
                    Box(b.Label, left + 36, cy - BtnD / 2, Math.Max(0, b.Width - 44), BtnD);
                }
            }
            // The tray's divider, before its button.
            bool divider = dividerAt >= 0;
            if (_dividerA < 0) (_dividerA, _dividerX) = (divider ? 1 : 0, Math.Max(dividerAt, 0));
            if (divider) _dividerX = Approach(_dividerX, dividerAt, dt, 16);
            _dividerA = Approach(_dividerA, divider ? 1 : 0, dt, divider ? 20 : 11);
            if (Math.Abs(_dividerA - (divider ? 1 : 0)) < 0.01) _dividerA = divider ? 1 : 0; else moving = true;
            if (divider && Math.Abs(_dividerX - dividerAt) >= 0.3) moving = true;
            _divider.Opacity = _dividerA;
            Put(_divider, w - _dividerX - 0.5, cy - 12, 1, 24);

            // The account, in what is left.
            const double Av = Design.ControlAvatarStandard;
            double x0 = edge, room = w - r;
            double nw = Math.Clamp(TextWidth(_user.Text, Design.TypeBody, true), 0, Math.Max(0, room - x0 - 70));
            Put(_avatar, x0 + Design.SpaceS, cy - Av / 2, Av, Av);
            Box(_initial, x0 + Design.SpaceS, cy - Av / 2, Av, Av);
            Box(_user, x0 + Design.SpaceS + Av + Design.SpaceS, cy - barH / 2, nw + 2, barH);
            return moving;
        }
    }

    // ---- The status entry: the control centre it opens, and the ring as it follows the levels ----

    private sealed class StatusScene : ModuleScene
    {
        private const double CW = Design.PopupWidth, CGap = Design.PopupGap, ModuleH = Design.RowXl,
            TopH = 2 * ModuleH + CGap, SliderH = Design.RowXl, Pad = Design.PopupPadModule;
        // control::kLeadX, kTextX: every module's leading column (36 wide) and where its words start.
        private const double LeadW = 36, LeadX = Pad + LeadW / 2, TextX = Pad + LeadW + Design.SpaceM;
        private const double Loop = 12000, LevelShowMs = 1500;
        // Pieces: connections, battery, casting, brightness, sound, then the modules' tiles in their order.
        private readonly PanelInk[] _inks = [.. Enumerable.Range(0, 5 + BarSettings.ControlModuleIds.Length).Select(_ => new PanelInk())];
        // Connections.
        private readonly Ellipse _wifiDisc;
        private readonly WifiFan _wifi = new();
        private readonly FrameworkElement _btBtn;
        private readonly TextBlock[] _rowTitle = new TextBlock[2], _rowSub = new TextBlock[2];
        // Battery (or power), casting, Stage Manager.
        private readonly Path _battTrack = RingPath(4), _battLevel = RingPath(4);
        private readonly IconView _battIcon, _castIcon;
        private readonly TextBlock _battTitle, _battSub, _castTitle, _castSub;
        // The optional modules (controlRows), a tile or round button for each place.
        private readonly ModuleTile[] _tiles;
        // The sliders.
        private readonly LevelRow _bright, _sound;
        private readonly FrameworkElement _chevron;
        // The levels the demonstration moves, and the ring's motion (BarPainter's StatusMotion).
        private readonly Microsoft.UI.Dispatching.DispatcherQueueTimer _tick;
        private StatusLook? _lastReal;
        private double _start, _volumeUntil, _brightUntil, _volumeMix, _brightMix, _fill = -1, _speed;
        private int _volume = 40, _brightness = 45;

        private sealed record Frame(double Left, double Top);
        private sealed class LevelRow { public required TextBlock Title, Value; public required LevelBarView Bar; }
        private sealed class ModuleTile
        {
            public required Ellipse Disc;
            public required Border Lit;
            public required IconView Icon;
            public required TextBlock Title, Sub;
        }

        public StatusScene(MainWindow m) : base(m, m.StatusStage, m.StatusCanvas)
        {
            var conn = _inks[0];
            _wifiDisc = new() { Fill = conn.Accent, IsHitTestVisible = false };
            _btBtn = SceneKit.IconButton(conn, Icon.Bluetooth, LeadW, KitStyle.Accent);
            Marks.Children.Add(_wifiDisc);
            Marks.Children.Add(_wifi);
            Marks.Children.Add(_btBtn);
            for (int i = 0; i < 2; i++)
            {
                Marks.Children.Add(_rowTitle[i] = Words(Design.TypeBody, conn.Text, true));
                Marks.Children.Add(_rowSub[i] = Words(Design.TypeFootnote, conn.Sub));
            }
            _rowTitle[0].Text = "Wi-Fi";
            _rowSub[0].Text = Loc.T("Connected");
            _rowTitle[1].Text = Loc.T("Bluetooth");
            _rowSub[1].Text = Loc.T("On");
            var batt = _inks[1];
            _battTrack.Stroke = batt.Track;
            _battIcon = Symbol(Icon.Bolt, IconSize.Sm, batt.Text);
            _battTitle = Words(Design.TypeHeadline, batt.Text, true);
            _battSub = Words(Design.TypeFootnote, batt.Sub);
            foreach (var e in new UIElement[] { _battTrack, _battLevel, _battIcon, _battTitle, _battSub })
            {
                Marks.Children.Add(e);
            }
            var cast = _inks[2];
            _castIcon = Symbol(Icon.DeviceDesktop, IconSize.Lg, cast.Text);
            _castTitle = Words(Design.TypeBody, cast.Text, true);
            _castTitle.Text = Loc.T("Cast");
            _castSub = Words(Design.TypeFootnote, cast.Sub);
            _castSub.Text = Loc.T("Wireless display");
            foreach (var e in new UIElement[] { _castIcon, _castTitle, _castSub })
            {
                Marks.Children.Add(e);
            }
            _tiles = [.. Enumerable.Range(0, BarSettings.ControlModuleIds.Length).Select(i =>
            {
                var ink = _inks[5 + i];
                var icon = Symbol(Icon.AccessPoint, IconSize.Lg, ink.Text);
                icon.RenderTransformOrigin = new Point(0.5, 0.5);
                icon.RenderTransform = new ScaleTransform();
                var tile = new ModuleTile
                {
                    Disc = new Ellipse { IsHitTestVisible = false }, Lit = Plate(ink.Accent, Design.RadiusXl), Icon = icon,
                    Title = Words(Design.TypeBody, ink.Text, true), Sub = Words(Design.TypeFootnote, ink.Sub),
                };
                tile.Lit.Opacity = 0.85;
                foreach (var e in new UIElement[] { tile.Lit, tile.Disc, tile.Icon, tile.Title, tile.Sub })
                {
                    Marks.Children.Add(e);
                }
                return tile;
            })];
            _bright = NewRow(_inks[3], Loc.T("Displays"), Icon.Sun);
            _sound = NewRow(_inks[4], Loc.T("Sound"), Icon.Volume2);
            _chevron = SceneKit.IconButton(_inks[4], Icon.ChevronRight, Design.ControlIconButtonSmall, KitStyle.Tinted);
            Marks.Children.Add(_chevron);
            _tick = m.DispatcherQueue.CreateTimer();
            _tick.Interval = TimeSpan.FromMilliseconds(250);
            _tick.Tick += (_, _) => { if (NeedsKick(Environment.TickCount64, StatusLook.Current())) Kick(); };
        }

        private LevelRow NewRow(PanelInk ink, string title, Icon icon)
        {
            var row = new LevelRow
            {
                Title = Words(Design.TypeBody, ink.Text, true),
                Value = Words(Design.TypeFootnote, ink.Sub, false, TextAlignment.Right),
                Bar = SceneKit.LevelBar(ink, 0, icon),
            };
            row.Title.Text = title;
            foreach (var e in new UIElement[] { row.Title, row.Value, row.Bar })
            {
                Marks.Children.Add(e);
            }
            return row;
        }

        // The modules' places (ControlRows.Place, as PlaceControlRows), their ids in order, the rows drawn.
        private List<ControlPlace> Places => ControlRows.Place(M.CurrentSettings.ControlRows, out _);
        private int RowCount { get { ControlRows.Place(M.CurrentSettings.ControlRows, out int n); return n; } }
        private static double ModulesHeight(int rows) => rows * (ModuleH + CGap); // ControlCenter::ModulesHeight
        // ControlCenter::MainHeight, with the modules' rows as they glide.
        private double MainH => TopH + CGap + Math.Max(0, _modH) + SliderH + CGap + SliderH;
        protected override bool IsOpen => M.CurrentSettings.ShowStatus;
        // As tall as three rows at least: the scene keeps its scale as modules come and go within them.
        protected override Size PopupSize => new(CW, TopH + CGap + ModulesHeight(Math.Max(3, RowCount)) + SliderH + CGap + SliderH);
        protected override Vector2 Anchor => new((float)(Bar!.StatusX >= 0 ? Bar.StatusX + (Bar.P + Bar.StatusExtra) / 2 : BarRight), (float)PopupBottom);

        // The modules in motion: a module added grows out of its place, one taken away shrinks into it, the
        // others glide to their new places and the panel grows or shrinks with its rows (motion::kPop).
        private sealed class ModuleMotion { public double X, Y, W, H, Vx, Vy, Vw, Vh, Grow, GrowV, Round, RoundV; public bool Leaving; }
        private static readonly Spring ModuleSpring = new(0.36, 0.62);
        private readonly Dictionary<string, ModuleMotion> _moving = [];
        private readonly List<string> _drawn = []; // the modules drawn, leaving ones included, in order
        private double _modH = -1, _modV;

        // ControlCenter::ModuleShapes: four cells to a row under the casting; a round button a circle in its cell's middle.
        private Rect[] ModuleTargets(List<ControlPlace> places)
        {
            double cellW = (CW - 3 * CGap) / 4, d = M.CurrentSettings.ControlButtonSize;
            return [.. places.Select(p =>
            {
                double left = p.Cell * (cellW + CGap), top = TopH + CGap + p.Row * (ModuleH + CGap);
                return p.Form == ModuleForm.Circle ? new Rect(left + (cellW - d) / 2, top + (ModuleH - d) / 2, d, d)
                                                   : new Rect(left, top, p.Span * cellW + (p.Span - 1) * CGap, ModuleH);
            })];
        }

        protected override bool Step(double dt)
        {
            var places = Places;
            var ids = places.Select(p => p.Id).ToList();
            var targets = ModuleTargets(places);
            bool first = _modH < 0, moving = false;
            for (int i = 0; i < ids.Count; i++)
            {
                double round = places[i].Form == ModuleForm.Circle ? 1 : 0;
                if (_moving.TryGetValue(ids[i], out var m)) { m.Leaving = false; continue; }
                var t = targets[i];
                _moving[ids[i]] = new ModuleMotion { X = t.X, Y = t.Y, W = t.Width, H = t.Height, Grow = first ? 1 : 0, Round = round };
            }
            foreach (var (id, m) in _moving) m.Leaving = !ids.Contains(id);
            _drawn.Clear();
            _drawn.AddRange(ids);
            _drawn.AddRange(_moving.Keys.Where(id => !ids.Contains(id)));
            double s = dt / 1000;
            foreach (var (id, m) in _moving)
            {
                int i = ids.IndexOf(id);
                if (i >= 0)
                {
                    ModuleSpring.Step(ref m.X, ref m.Vx, targets[i].X, s);
                    ModuleSpring.Step(ref m.Y, ref m.Vy, targets[i].Y, s);
                    ModuleSpring.Step(ref m.W, ref m.Vw, targets[i].Width, s);
                    ModuleSpring.Step(ref m.H, ref m.Vh, targets[i].Height, s);
                    ModuleSpring.Step(ref m.Round, ref m.RoundV, places[i].Form == ModuleForm.Circle ? 1 : 0, s);
                }
                ModuleSpring.Step(ref m.Grow, ref m.GrowV, m.Leaving ? 0 : 1, s);
                moving |= Math.Abs(m.GrowV) > 0.002 || Math.Abs(m.RoundV) > 0.002 || Math.Abs(m.Vx) + Math.Abs(m.Vy) + Math.Abs(m.Vw) + Math.Abs(m.Vh) > 0.05 ||
                          Math.Abs(m.Grow - (m.Leaving ? 0 : 1)) > 0.002 ||
                          (i >= 0 && Math.Abs(m.X - targets[i].X) + Math.Abs(m.Y - targets[i].Y) +
                                     Math.Abs(m.W - targets[i].Width) + Math.Abs(m.H - targets[i].Height) > 0.05);
            }
            foreach (string id in _moving.Where(kv => kv.Value.Leaving && kv.Value.Grow < 0.02).Select(kv => kv.Key).ToList()) _moving.Remove(id);
            double goal = ModulesHeight(places.Count == 0 ? 0 : places.Max(p => p.Row) + 1);
            if (first) _modH = goal;
            ModuleSpring.Step(ref _modH, ref _modV, goal, s);
            if (Math.Abs(_modH - goal) < 0.05 && Math.Abs(_modV) < 0.05) (_modH, _modV) = (goal, 0);
            else moving = true;
            return moving;
        }

        // A module's glass now: its place, grown by its share.
        private Rect ModuleNow(string id)
        {
            if (!_moving.TryGetValue(id, out var m)) return Rect.Empty;
            double g = Math.Clamp(m.Grow, 0, 1.08), w = m.W * g, h = m.H * g;
            return new Rect(m.X + (m.W - w) / 2, m.Y + (m.H - h) / 2, Math.Max(0.01, w), Math.Max(0.01, h));
        }

        // ControlCenter::MainShapes: connections; battery over casting; brightness; sound; then the modules, each with its
        // corners (a round button's a circle's, gliding there as a module changes form).
        private (Rect R, double Radius)[] RoundedShapes
        {
            get
            {
                double col = (CW - CGap) / 2, sliders = TopH + CGap + Math.Max(0, _modH), r = Math.Min(Radius, Design.RadiusXl);
                var shapes = new List<(Rect, double)>
                {
                    (new(0, 0, col, TopH), r), (new(col + CGap, 0, col, (TopH - CGap) / 2), r),
                    (new(col + CGap, (TopH - CGap) / 2 + CGap, col, (TopH - CGap) / 2), r),
                    (new(0, sliders, CW, SliderH), r), (new(0, sliders + SliderH + CGap, CW, SliderH), r),
                };
                foreach (string id in _drawn)
                {
                    var m = ModuleNow(id);
                    if (m.IsEmpty || m.Width <= 1) continue;
                    double round = Math.Clamp(_moving[id].Round, 0, 1);
                    shapes.Add((m, r + (Math.Min(m.Width, m.Height) / 2 - r) * round));
                }
                return [.. shapes];
            }
        }

        private Rect[] Shapes => [.. RoundedShapes.Select(s => s.R)];

        protected override (GlassTile[] Tiles, object State) Pieces()
        {
            double left = BarRight - CW * S, top = PopupBottom - MainH * S;
            return (RoundedShapes.Select(s => new GlassTile(left + s.R.X * S, top + s.R.Y * S, s.R.Width * S, s.R.Height * S, s.Radius * S)).ToArray(),
                    new Frame(left, top));
        }

        protected override void Ink(int piece, bool dark) => _inks[piece].Set(dark);

        protected override void Entered()
        {
            (_start, _volumeUntil, _brightUntil, _volumeMix, _brightMix, _speed) = (Environment.TickCount64, 0, 0, 0, 0, 0);
            (_fill, _volume, _brightness, _lastReal) = (-1, 40, 45, null);
            (_modH, _modV) = (-1, 0); // the modules as they are, without a glide
            _moving.Clear();
            Step(0);
            if (!M._scenesPaused) _tick.Start();
        }

        protected override void Left() => _tick.Stop(); protected override void Paused() => _tick.Stop(); protected override void Resumed() => _tick.Start();

        // The demonstration: the volume up, the brightness up, the volume down, the brightness down,
        // as dragging the sliders does; each change shows on the ring for a while.
        private static double Ramp(double t, double at, double from, double to)
        { double u = Math.Clamp((t - at) / 700, 0, 1); return from + (to - from) * u * u * (3 - 2 * u); }

        private static (int Volume, int Brightness) DemoLevels(double t, bool laptop) =>
            ((int)Math.Round(t < 4000 ? Ramp(t, 800, 40, 80) : Ramp(t, 6400, 80, 40)),
             laptop ? (int)Math.Round(t < 7000 ? Ramp(t, 3600, 45, 85) : Ramp(t, 9200, 85, 45)) : 45);

        private static bool InRamp(double t, bool laptop) =>
            (t >= 800 && t <= 1500) || (t >= 6400 && t <= 7100) || (laptop && ((t >= 3600 && t <= 4300) || (t >= 9200 && t <= 9900)));

        private bool NeedsKick(long now, StatusLook real)
        {
            if (Ticking) return false;
            if (!HasFrame || real != _lastReal || _volumeMix > 0.001 || _brightMix > 0.001 || Math.Abs(_speed) > 0.001) return true;
            if ((_volumeUntil > 0 && now >= _volumeUntil) || (_brightUntil > 0 && now >= _brightUntil)) return true;
            if (!IsOpen) return false;
            double t = Math.Max(0, now - _start) % Loop;
            return InRamp(t, real.Battery) || DemoLevels(t, real.Battery) != (_volume, _brightness);
        }

        protected override StatusLook BarStatus() => Look();

        private StatusLook Look() => StatusLook.Current() is var r
            ? r with { Fill = _fill < 0 ? r.Fill : _fill, Volume = _volume, VolumeMix = _volumeMix, BrightMix = _brightMix } : null!;

        private static bool ApproachSnap(ref double v, double to, double dt)
        {
            v = Approach(v, to, dt, 12);
            if (Math.Abs(v - to) >= 0.001) return true;
            v = to; return false;
        }

        protected override bool Arrange(object state, double dt)
        {
            var f = (Frame)state;
            PlaceMarks(f.Left, f.Top);
            var real = StatusLook.Current();
            _lastReal = real;
            bool laptop = real.Battery, moving = false;
            double t = Math.Max(0, Now - _start) % Loop;
            if (IsOpen)
            {
                var (volume, brightness) = DemoLevels(t, laptop);
                if (volume != _volume) { _volumeUntil = Now + LevelShowMs; _brightUntil = 0; moving = true; }
                if (brightness != _brightness) { _brightUntil = Now + LevelShowMs; _volumeUntil = 0; moving = true; }
                (_volume, _brightness) = (volume, brightness);
                if (InRamp(t, laptop)) moving = true;
            }
            bool showVolume = Now < _volumeUntil, showBright = Now < _brightUntil;
            if (!showVolume) _volumeUntil = 0;
            if (!showBright) _brightUntil = 0;
            moving |= ApproachSnap(ref _volumeMix, showVolume ? 1 : 0, dt);
            moving |= ApproachSnap(ref _brightMix, showBright ? 1 : 0, dt);
            double target = showBright ? _brightness / 100.0 : (showVolume || !laptop) ? _volume / 100.0 : real.Fill;
            if (_fill < 0) _fill = target;
            SmoothSpring.Step(ref _fill, ref _speed, target, dt / 1000);
            if (Math.Abs(_fill - target) >= 0.001 || Math.Abs(_speed) >= 0.001) moving = true;
            else (_fill, _speed) = (target, 0);
            UpdateBarStatus(Look());

            ArrangeConnections();
            ArrangeTiles(real);
            ArrangeRow(_bright, Shapes[3], _brightness, Icon.Sun, laptop, laptop ? $"{_brightness}%" : Loc.T("Not adjustable"), _inks[3], false);
            ArrangeRow(_sound, Shapes[4], _volume, StatusGlyph.VolumeIcon(Look()), true, $"{_volume}%", _inks[4], true);
            return moving;
        }

        private void ArrangeConnections()
        {
            var c = Shapes[0];
            // PaintMainConnections: each row's plate 8 in from the module, the two 4 apart; the disc on the leading column.
            const double Inset = Design.SpaceS, Between = Design.SpaceXs, Disc = LeadX - LeadW / 2, Words = TextX;
            double rh = (TopH - 2 * Inset - Between) / 2;
            for (int i = 0; i < 2; i++)
            {
                double cy = c.Y + Inset + i * (rh + Between) + rh / 2;
                Box(_rowTitle[i], c.X + Words, cy - 18, c.Width - Words - Pad, 18);
                Box(_rowSub[i], c.X + Words, cy, c.Width - Words - Pad, 18);
                if (i == 0)
                {
                    Put(_wifiDisc, c.X + Disc, cy - LeadW / 2, LeadW, LeadW);
                    var on = _inks[0].AccentText.Color;
                    _wifi.Update(c.X + Disc + LeadW / 2, cy, 13, 3, on, on);
                }
                else
                {
                    Put(_btBtn, c.X + Disc, cy - LeadW / 2, LeadW, LeadW);
                }
            }
        }

        private void ArrangeTiles(StatusLook real)
        {
            // Battery: the level's ring (its size kept), the level and the state; a desktop's power instead.
            var b = Shapes[1];
            var ink = _inks[1];
            double cx = b.X + LeadX, cy = b.Y + b.Height / 2;
            _battTrack.Visibility = _battLevel.Visibility = real.Battery ? Visibility.Visible : Visibility.Collapsed;
            if (real.Battery)
            {
                int pct = Math.Clamp(real.Percent, 0, 100);
                _battTrack.Data = new EllipseGeometry { Center = new Point(cx, cy), RadiusX = 15, RadiusY = 15 };
                _battLevel.Data = StatusGlyph.Arc(cx, cy, 15, -90, Math.Max(0.01, Math.Min(359.99, 360 * pct / 100.0)));
                _battLevel.Stroke = real.Charging ? ink.Green : pct <= 20 ? ink.Red : ink.Text;
                _battIcon.Visibility = real.Charging ? Visibility.Visible : Visibility.Collapsed;
                if (_battIcon.Size != IconSize.Sm) _battIcon.Size = IconSize.Sm;
                Put(_battIcon, cx - 12, cy - 12, 24, 24);
                _battTitle.FontSize = Design.TypeHeadline;
                _battTitle.Text = $"{pct}%";
                _battSub.Text = real.Charging ? (pct >= 100 ? Loc.T("Fully charged") : Loc.T("Charging")) : Loc.T("On battery");
            }
            else
            {
                _battIcon.Visibility = Visibility.Visible;
                if (_battIcon.Size != IconSize.Lg) _battIcon.Size = IconSize.Lg;
                Put(_battIcon, cx - 20, cy - 20, 40, 40);
                _battTitle.FontSize = Design.TypeBody;
                _battTitle.Text = Loc.T("Power");
                _battSub.Text = Loc.T("Plugged in");
            }
            Box(_battTitle, b.X + TextX, cy - 18, b.Width - TextX - Pad, 19);
            Box(_battSub, b.X + TextX, cy + 1, b.Width - TextX - Pad, 17);

            // Casting.
            var k = Shapes[2];
            double kx = k.X + LeadX, ky = k.Y + k.Height / 2;
            Put(_castIcon, kx - 20, ky - 20, 40, 40);
            Box(_castTitle, k.X + TextX, ky - 18, k.Width - TextX - Pad, 19);
            Box(_castSub, k.X + TextX, ky + 1, k.Width - TextX - Pad, 17);

            ArrangeModules();
        }

        // ControlCenter::PaintModule: a tile's round switch, its name and state; a round button's symbol alone, the whole
        // button lit when on. Stage Manager's shows the setting; the system's switches are shown as they would be with
        // nothing read yet: off; the actions say what they open.
        private void ArrangeModules()
        {
            var shown = _drawn.Where(id => ModuleNow(id) is { IsEmpty: false, Width: > 1 }).ToList();
            for (int i = 0; i < _tiles.Length; i++)
            {
                var tile = _tiles[i];
                bool visible = i < shown.Count;
                foreach (var e in new UIElement[] { tile.Disc, tile.Lit, tile.Icon, tile.Title, tile.Sub })
                    e.Visibility = visible ? Visibility.Visible : Visibility.Collapsed;
                if (!visible) continue;
                string id = shown[i];
                var r = ModuleNow(id);
                var ink = _inks[5 + i];
                var motion = _moving[id];
                double fade = Math.Clamp((motion.Grow - 0.35) / 0.65, 0, 1);
                foreach (var e in new UIElement[] { tile.Disc, tile.Icon, tile.Title, tile.Sub }) e.Opacity = fade;
                bool stage = id == "stage", on = stage && M.CurrentSettings.StageManager, wide = r.Width > CW / 2;
                bool action = BarSettings.ControlActionIds.Contains(id), round = motion.Round > 0.5;
                var wantIcon = ModuleIcon(id);
                if (tile.Icon.Icon != wantIcon) tile.Icon.Icon = wantIcon;
                var wantBrush = on ? ink.AccentText : ink.Text;
                if (tile.Icon.Foreground != wantBrush) tile.Icon.Foreground = wantBrush;
                double grow = Math.Clamp(motion.Grow, 0.05, 1);
                var scale = (ScaleTransform)tile.Icon.RenderTransform;
                scale.ScaleX = scale.ScaleY = grow;
                tile.Lit.Opacity = 0.85 * fade;
                if (round)
                {
                    // Off, a faint plate under the symbol; on, the whole button lit. The symbol as large as the tiles'.
                    double cx0 = r.X + r.Width / 2, cy0 = r.Y + r.Height / 2;
                    tile.Lit.Visibility = Visibility.Collapsed;
                    tile.Disc.Fill = on ? ink.Accent : ink.Card;
                    tile.Disc.Opacity = (on ? 0.85 : 1) * fade;
                    Put(tile.Disc, r.X, r.Y, r.Width, r.Height);
                    Put(tile.Icon, cx0 - 20, cy0 - 20, 40, 40);
                    tile.Title.Visibility = tile.Sub.Visibility = Visibility.Collapsed;
                    continue;
                }
                // A tile: the symbol bare, the whole tile lit when on, its words white.
                tile.Disc.Visibility = Visibility.Collapsed;
                tile.Lit.Visibility = on ? Visibility.Visible : Visibility.Collapsed;
                tile.Lit.CornerRadius = new CornerRadius(Math.Min(Radius, Design.RadiusXl));
                Put(tile.Lit, r.X, r.Y, r.Width, r.Height);
                double cx = r.X + LeadX, cy = r.Y + r.Height / 2; // the leading column
                Put(tile.Icon, cx - 20, cy - 20, 40, 40);
                tile.Title.Text = Loc.T(ModuleTitle(id));
                tile.Title.Foreground = on ? ink.AccentText : ink.Text;
                tile.Sub.Foreground = on ? ink.AccentText : ink.Sub;
                tile.Sub.Opacity = (on ? 0.8 : 1) * fade;
                tile.Sub.Text = action ? Loc.T(ModuleNote(id))
                    : !on ? Loc.T("Off")
                    : !wide ? Loc.T("On")
                    : Loc.T(M.CurrentSettings.StageOnRight ? "On · recent apps on the right" : "On · recent apps on the left");
                Box(tile.Title, r.X + TextX, cy - 18, Math.Max(0, r.Width - TextX - Pad), 18);
                Box(tile.Sub, r.X + TextX, cy, Math.Max(0, r.Width - TextX - Pad), 18);
            }
        }

        // PaintSlider: the title, the value on the right, a wide pill filled from the left with the symbol at its start.
        private void ArrangeRow(LevelRow row, Rect card, int value, Icon icon, bool enabled, string right, PanelInk ink, bool more)
        {
            row.Title.Foreground = enabled ? ink.Text : ink.Faint;
            row.Value.Foreground = enabled ? ink.Sub : ink.Faint;
            row.Value.Text = right;
            Box(row.Title, card.X + Pad, card.Y + Pad, card.Width - 130 - Pad, Design.TypeBodyLine);
            Box(row.Value, card.Right - 130, card.Y + Pad, 130 - Pad - (more ? 32 : 0), Design.TypeBodyLine);
            const double BarH = Design.ControlSliderLevelBar;
            Put(row.Bar, card.X + Pad, card.Bottom - Pad - BarH, card.Width - 2 * Pad, BarH);
            row.Bar.Set(value / 100.0, icon, enabled);
            if (more)
            {
                const double D = Design.ControlIconButtonSmall;
                Put(_chevron, card.Right - Pad - D, card.Y + Pad - 2, D, D);
            }
        }
    }
}
