using System.Numerics;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Windows.Foundation;

namespace Atrium.Settings;

// Launchpad's preview (ui/launchpad.cpp, drawn smaller): its window of glass in the middle of the
// screen (under a black veil, light ink, with the original color), the search field, a page of apps that
// settle from a little larger as it opens, the page dots.
public sealed partial class MainWindow
{
    private sealed class LaunchpadScene : ModuleScene
    {
        private const int Cols = 6, Rows = 3;
        private const double CellW = 92, CellH = 88, IconPx = 44, SideW = 40, SearchTop = Design.SpaceXl, SearchW = 240, SearchH = Design.ControlFieldHeight;
        private const double CatTop = SearchTop + SearchH + Design.SpaceM, CatH = Design.ControlChipHeight, CatGap = Design.SpaceS;
        private const double GridTop = CatTop + CatH + Design.SpaceL, DotsFromBottom = Design.SpaceXl, MinRadius = 26, OpenMs = 300;
        private const double CW = Cols * CellW + 2 * SideW, CH = GridTop + Rows * CellH + 2 * DotsFromBottom;
        private static readonly string[] Categories = ["All", "Productivity", "Utilities"];
        // A page of apps, drawn here: a name, a symbol, a colour.
        private static readonly (string Name, Icon Icon, uint Top, uint Bottom)[] Apps =
        [
            ("File Explorer", Icon.Folder, 0xFFD66B, 0xF2A922), ("Browser", Icon.World, 0x5AC8FA, 0x0A84FF), ("Mail", Icon.Mail, 0x6AAEFF, 0x2D6BEA),
            ("Calendar", Icon.Calendar, 0xFF7A70, 0xE5383B), ("Photos", Icon.Photo, 0xFFB86B, 0xF0623A), ("Music", Icon.Music, 0xFF6F91, 0xE0245E),
            ("Settings", Icon.Settings, 0xA7AFBC, 0x67707D), ("Notepad", Icon.Note, 0x7DD3C0, 0x2BA58C), ("Calculator", Icon.Calculator, 0x8E9AAF, 0x4A5568),
            ("Maps", Icon.MapPin, 0x7CDB8A, 0x30B158), ("Camera", Icon.Camera, 0x9DA6B5, 0x515A68), ("Clock", Icon.Clock, 0xB39DFF, 0x6E56CF),
            ("Weather", Icon.Sun, 0x8CD3FF, 0x3A8DDE), ("Store", Icon.ShoppingBag, 0x6FA8FF, 0x3355D6), ("Terminal", Icon.Terminal2, 0x5C6370, 0x2B2F36),
            ("Videos", Icon.Video, 0xC58CFF, 0x8B3FE0), ("Notes", Icon.Note, 0xFFE27A, 0xF5C400), ("Contacts", Icon.User, 0xB8C2CC, 0x7A8592),
        ];

        private readonly PanelInk _ink = new();
        private readonly Border _veil = new()
        {
            IsHitTestVisible = false,
            Background = new SolidColorBrush(Microsoft.UI.ColorHelper.FromArgb(115, 0, 0, 0)), // kVeil
        };
        private bool _glassDark;
        private readonly FrameworkElement _search, _catAdd, _dots;
        private readonly (FrameworkElement Chip, double Width)[] _chips;
        private readonly Grid[] _icons = new Grid[Apps.Length];
        private readonly TextBlock[] _names = new TextBlock[Apps.Length];
        private double _opened = double.MaxValue;

        private sealed record Frame(double Left, double Top);

        public LaunchpadScene(MainWindow m, Border stage, Canvas root) : base(m, stage, root)
        {
            ContinuousCorners.SetEnabled(_veil, true);
            Marks.Children.Add(_veil);
            _search = SceneKit.Field(_ink, placeholder: Loc.T("Search"));
            Marks.Children.Add(_search);
            _chips = [.. Categories.Select((name, i) =>
            {
                string label = Loc.T(name, "launchpad");
                var chip = SceneKit.Chip(_ink, label, selected: i == 0);
                Marks.Children.Add(chip);
                return (chip, Math.Max(Design.ControlChipHeight, SceneKit.ChipWidth(label)));
            })];
            _catAdd = SceneKit.IconButton(_ink, Icon.Plus, Design.ControlIconButtonStandard, KitStyle.Plain);
            Marks.Children.Add(_catAdd);
            for (int i = 0; i < Apps.Length; i++)
            {
                _icons[i] = DrawnIcon(Apps[i].Icon, Apps[i].Top, Apps[i].Bottom);
                _icons[i].RenderTransformOrigin = new Point(0.5, 0.5);
                _icons[i].RenderTransform = new ScaleTransform();
                _names[i] = Words(Design.TypeFootnote, _ink.Text, false, TextAlignment.Center);
                _names[i].Text = Loc.T(Apps[i].Name);
                Marks.Children.Add(_icons[i]);
                Marks.Children.Add(_names[i]);
            }
            _dots = SceneKit.PageDots(_ink, 3, 0);
            Marks.Children.Add(_dots);
        }

        protected override bool IsOpen => M.CurrentSettings.Launchpad || OnMaterialPage;
        protected override MaterialSurface Surface => MaterialSurface.Launchpad;
        protected override Size PopupSize => new(CW, CH);
        protected override Vector2 Anchor => new(
            (float)(Bar!.LaunchX >= 0 ? Bar.LaunchX + Bar.P / 2 : Bar.StartX >= 0 ? Bar.StartX + Bar.P / 2 : Bar.BarX + Bar.P / 2),
            (float)PopupBottom);
        private bool Tint => M.CurrentSettings.LaunchpadMaterial == "tint";
        private bool Full => M.CurrentSettings.LaunchpadLayout == "fullscreen";
        protected override void Ink(int piece, bool dark) => _ink.Set((_glassDark = dark) && !Tint);
        protected override void Entered() => _opened = double.MaxValue;
        protected override void PoppedIn() => _opened = Now;

        // In the middle of the stage above the bar, as the window is in the middle of the screen; full screen,
        // the glass over all of the stage and the apps in its middle.
        protected override (GlassTile[] Tiles, object State) Pieces()
        {
            double w = CW * S, h = CH * S;
            double left = (W - w) / 2, top = Math.Max(12, (PopupBottom - h) / 2);
            var glass = Full ? new GlassTile(0, 0, W, H, 0) : new GlassTile(left, top, w, h, Math.Max(Radius, MinRadius) * S);
            return (new[] { glass }, new Frame(left, top));
        }

        protected override bool Arrange(object state, double dt)
        {
            var f = (Frame)state;
            PlaceMarks(f.Left, f.Top);
            _ink.Set(_glassDark && !Tint);
            _veil.Visibility = Tint ? Visibility.Visible : Visibility.Collapsed;
            _veil.CornerRadius = new CornerRadius(Full ? 0 : Math.Max(Radius, MinRadius));
            if (Full) Put(_veil, -f.Left / S, -f.Top / S, W / S, H / S);
            else Put(_veil, 0, 0, CW, CH);
            Put(_search, (CW - SearchW) / 2, SearchTop, SearchW, SearchH);
            double catTotal = _chips.Sum(c => c.Width + CatGap) + Design.ControlIconButtonStandard;
            double cx = (CW - catTotal) / 2;
            foreach (var (chip, width) in _chips)
            {
                Put(chip, cx, CatTop, width, CatH);
                cx += width + CatGap;
            }
            Put(_catAdd, cx, CatTop, Design.ControlIconButtonStandard, Design.ControlIconButtonStandard);
            // The apps settle from a little larger as the window fades in.
            double e = _opened == double.MaxValue ? 0 : Motion.EaseOut(Math.Clamp((Now - _opened) / OpenMs, 0, 1)), k = 1 + 0.08 * (1 - e);
            bool hideLabels = M.CurrentSettings.LaunchpadHideLabels;
            for (int i = 0; i < Apps.Length; i++)
            {
                double x = SideW + i % Cols * CellW, y = GridTop + i / Cols * CellH;
                double top = y + (hideLabels ? (CellH - IconPx) / 2 : (CellH - IconPx - Design.SpaceS - Design.TypeFootnoteLine) / 2);
                Put(_icons[i], x + (CellW - IconPx) / 2, top, IconPx, IconPx);
                var scale = (ScaleTransform)_icons[i].RenderTransform;
                scale.ScaleX = scale.ScaleY = k;
                _icons[i].Opacity = e;
                _names[i].Visibility = hideLabels ? Visibility.Collapsed : Visibility.Visible;
                if (!hideLabels)
                {
                    Box(_names[i], x + 4, top + IconPx + Design.SpaceS, CellW - 8, Design.TypeFootnoteLine);
                    _names[i].Opacity = e;
                }
            }
            double dotsW = SceneKit.PageDotsWidth(3);
            Put(_dots, (CW - dotsW) / 2, CH - DotsFromBottom - Design.ControlDotsSize / 2, dotsW, Design.ControlDotsSize);
            return _opened == double.MaxValue || Now - _opened < OpenMs;
        }
    }
}
