using System.Numerics;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Windows.Foundation;

namespace Atrium.Settings;

// Spotlight's preview (ui/spotlight.cpp, drawn smaller): its field of glass a fifth of the way down the
// screen, a few letters typed, and the results below in their sections, the first one picked.
public sealed partial class MainWindow
{
    private sealed class SpotlightScene : ModuleScene
    {
        private const double CW = 560, FieldH = Design.ControlFieldHeightLarge, RowH = Design.RowS, HeaderH = 24, ListPad = Design.SpaceS,
            RowInset = Design.SpaceS, IconPx = Design.IconLgBox, Radius0 = 18;
        private const double ScopeD = Design.ControlChipHeight, ScopeStep = ScopeD + Design.SpaceXs;
        private static readonly Icon[] ScopeIcons = [Icon.LayoutGrid, Icon.Folder, Icon.Settings];
        // What the preview finds: a section's header (Icon null) or a row.
        private static readonly (string Text, string? Detail, Icon? Icon, uint Top, uint Bottom)[] Lines =
        [
            ("Top Hit", null, null, 0, 0),
            ("Calculator", null, Icon.Calculator, 0x8E9AAF, 0x4A5568),
            ("Applications", null, null, 0, 0),
            ("Calendar", null, Icon.Calendar, 0xFF7A70, 0xE5383B),
            ("Camera", null, Icon.Camera, 0x9DA6B5, 0x515A68),
            ("Documents", null, null, 0, 0),
            ("Calendar 2026.xlsx", "Documents", Icon.File, 0x7CDB8A, 0x30B158),
            ("Camera roll notes.docx", "Documents|Projects", Icon.File, 0x6AAEFF, 0x2D6BEA),
        ];

        private readonly PanelInk _ink = new();
        private readonly FrameworkElement _field;
        private readonly FrameworkElement[] _scopes;
        private readonly Border _divider = new() { IsHitTestVisible = false };
        private readonly FrameworkElement[] _lines = new FrameworkElement[Lines.Length];

        private sealed record Frame(double Left, double Top);

        public SpotlightScene(MainWindow m, Border stage, Canvas root) : base(m, stage, root)
        {
            _field = SceneKit.Field(_ink, text: "Ca", large: true, focused: true, caret: true, clear: true);
            Marks.Children.Add(_field);
            _scopes = [.. ScopeIcons.Select(icon =>
            {
                var chip = SceneKit.Chip(_ink, "", icon);
                Marks.Children.Add(chip);
                return chip;
            })];
            _divider.Background = _ink.Divider;
            Marks.Children.Add(_divider);
            bool picked = false;
            double rowR = Math.Max(Radius0 - RowInset, Design.RadiusConcentricMin);
            for (int i = 0; i < Lines.Length; i++)
            {
                var line = Lines[i];
                if (line.Icon is null)
                {
                    var header = SceneKit.SectionHeader(_ink, Loc.T(line.Text));
                    _lines[i] = header;
                    Marks.Children.Add(header);
                    continue;
                }
                bool first = !picked;
                picked = true;
                var lead = DrawnIcon(line.Icon.Value, line.Top, line.Bottom);
                lead.Width = IconPx;
                lead.Height = IconPx;
                string? detail = line.Detail is null
                    ? null
                    : string.Join(" \u203A ", line.Detail.Split('|').Select(t => Loc.T(t)));
                var trail = first ? SceneKit.IconButton(_ink, Icon.FolderOpen, Design.ControlIconButtonSmall, KitStyle.OnAccent) : null;
                var row = SceneKit.Row(_ink, rowR, Loc.T(line.Text), lead: lead, trail: trail, selected: first, detail: detail);
                _lines[i] = row;
                Marks.Children.Add(row);
            }
        }

        protected override bool IsOpen => M.CurrentSettings.Spotlight || OnMaterialPage;
        protected override MaterialSurface Surface => MaterialSurface.Spotlight;
        private static double ListH => Lines.Sum(l => l.Icon is null ? HeaderH : RowH);
        private static double CH => FieldH + 2 * ListPad + ListH;
        protected override Size PopupSize => new(CW, CH);
        protected override Vector2 Anchor => new((float)(W / 2), (float)(H * 0.18 + FieldH * S / 2));
        protected override void Ink(int piece, bool dark) => _ink.Set(dark);

        protected override (GlassTile[] Tiles, object State) Pieces()
        {
            double w = CW * S, h = CH * S, left = (W - w) / 2, top = Math.Max(10, H * 0.14);
            return (new[] { new GlassTile(left, top, w, h, Math.Max(Radius, Radius0) * S) }, new Frame(left, top));
        }

        protected override bool Arrange(object state, double dt)
        {
            var f = (Frame)state;
            PlaceMarks(f.Left, f.Top);
            double scope0Left = CW - 20 - ScopeD - 2 * ScopeStep;
            Put(_field, 0, 0, scope0Left, FieldH);
            for (int i = 0; i < _scopes.Length; i++)
            {
                Put(_scopes[i], CW - 20 - ScopeD - (2 - i) * ScopeStep, (FieldH - ScopeD) / 2, ScopeD, ScopeD);
            }
            Put(_divider, Design.SpaceL, FieldH, CW - 2 * Design.SpaceL, 1);
            double rowR = Math.Max(Math.Max(Radius, Radius0) - RowInset, Design.RadiusConcentricMin);
            double y = FieldH + ListPad;
            for (int i = 0; i < Lines.Length; i++)
            {
                bool header = Lines[i].Icon is null;
                double h = header ? HeaderH : RowH;
                if (header)
                {
                    Box((TextBlock)_lines[i], RowInset + Design.SpaceM, y + 6, CW - 2 * RowInset - 2 * Design.SpaceM, h - 6);
                }
                else
                {
                    if (_lines[i] is Grid g && g.Children[0] is Border plate)
                    {
                        plate.CornerRadius = new(rowR);
                    }
                    Put(_lines[i], RowInset, y + 1, CW - 2 * RowInset, h - 2);
                }
                y += h;
            }
            return false;
        }
    }
}
