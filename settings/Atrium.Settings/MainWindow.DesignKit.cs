using Microsoft.UI;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;

namespace Atrium.Settings;

// The design language page's icon set and control library (DESIGN.md §7, CONTROLS.md): the set as
// a specimen with the five icon boxes, and the controls themselves, live, as this app uses them.
public sealed partial class MainWindow
{
    private static (IconSize Size, double Box, double Live, double Square, double Circle, double Stroke, string Use)[] IconBoxes =>
    [
        (IconSize.Xs, Design.IconXsBox, Design.IconXsLive, Design.IconXsSquare, Design.IconXsCircle, Design.IconXsStroke,
            Loc.T("Round badges up to 16 across")),
        (IconSize.Sm, Design.IconSmBox, Design.IconSmLive, Design.IconSmSquare, Design.IconSmCircle, Design.IconSmStroke,
            Loc.T("Menu bar, menus, buttons and fields")),
        (IconSize.Md, Design.IconMdBox, Design.IconMdLive, Design.IconMdSquare, Design.IconMdCircle, Design.IconMdStroke,
            Loc.T("Panel rows, the tray, the settings sidebar")),
        (IconSize.Lg, Design.IconLgBox, Design.IconLgLive, Design.IconLgSquare, Design.IconLgCircle, Design.IconLgStroke,
            Loc.T("Control centre modules, Spotlight, large controls")),
        (IconSize.Xl, Design.IconXlBox, Design.IconXlLive, Design.IconXlSquare, Design.IconXlCircle, Design.IconXlStroke,
            Loc.T("Widgets, large Control centre icons")),
    ];

    // ---- Icons: every icon of the set, then one icon in the five boxes ----

    private static Border IconsCard()
    {
        var set = new VariableSizedWrapGrid { Orientation = Orientation.Horizontal, ItemWidth = 48, ItemHeight = 48 };
        foreach (var icon in Enum.GetValues<Icon>())
        {
            var cell = new Grid { Background = new SolidColorBrush(Colors.Transparent) };
            cell.Children.Add(new IconView { Icon = icon, Size = IconSize.Lg, Foreground = Tokens.Brush("InkBrush") });
            ToolTipService.SetToolTip(cell, icon.ToString());
            set.Children.Add(cell);
        }

        var boxes = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 32, Margin = new Thickness(0, 8, 0, 0) };
        foreach (var (size, box, _, _, _, stroke, _) in IconBoxes)
        {
            var frame = new Grid { Width = box, Height = box, VerticalAlignment = VerticalAlignment.Bottom };
            frame.Children.Add(new Rectangle { Style = StyleOf("GlyphFaintStyle"), StrokeDashArray = [2, 2] });
            frame.Children.Add(new IconView { Icon = Icon.Bell, Size = size, Foreground = Tokens.Brush("InkBrush") });
            var holder = new Grid { Height = Design.IconXlBox };
            holder.Children.Add(frame);
            var s = new StackPanel { Spacing = 8 };
            s.Children.Add(holder);
            s.Children.Add(Tabular(Text(box.ToString(), "RowTitleStyle")));
            s.Children.Add(Tabular(Text(Loc.F("Stroke {0}", stroke), "FootnoteStyle")));
            boxes.Children.Add(s);
        }

        var body = new StackPanel { Spacing = 16 };
        body.Children.Add(set);
        body.Children.Add(new Rectangle { Height = 1, Fill = Tokens.Brush("SeparatorBrush") });
        body.Children.Add(boxes);
        return Card(body);
    }

    // ---- Controls: the library's controls, live ----

    private Border ControlsCard()
    {
        var grid = new ResponsiveGrid { MinCellWidth = 240, Gap = 32 };
        static StackPanel Row(params UIElement[] items)
        {
            var r = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 12, VerticalAlignment = VerticalAlignment.Center };
            foreach (var i in items) r.Children.Add(i);
            return r;
        }
        void Add(string name, string spec, UIElement sample)
        {
            var stage = new Grid { MinHeight = 48 };
            if (sample is FrameworkElement f) f.VerticalAlignment = VerticalAlignment.Center;
            stage.Children.Add(sample);
            var s = new StackPanel { Spacing = 4 };
            s.Children.Add(stage);
            s.Children.Add(Text(name, "RowTitleStyle"));
            s.Children.Add(Tabular(Text(spec, "FootnoteStyle")));
            grid.Children.Add(s);
        }
        Button IconButton(Icon icon, string name)
        {
            var b = new Button { Style = StyleOf("IconButtonStyle"), Content = new IconView { Icon = icon, Size = IconSize.Sm } };
            Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(b, name);
            ToolTipService.SetToolTip(b, name);
            return b;
        }

        Add(Loc.T("Button"), Loc.F("Height {0} · capsule · one accent button per view", Design.ControlButtonHeight),
            Row(new Button { Content = Loc.T("Cancel") }, new Button { Content = Loc.T("Done"), Style = StyleOf("PrimaryButtonStyle") }));
        Add(Loc.T("Icon button"), Loc.F("{0} / {1} / {2} · shrinks to {3} when pressed", Design.ControlIconButtonSmall,
                Design.ControlIconButtonStandard, Design.ControlIconButtonLarge, Design.ControlIconButtonPressScale),
            Row(IconButton(Icon.Plus, Loc.T("Add")), IconButton(Icon.Pencil, Loc.T("Rename")), IconButton(Icon.Trash, Loc.T("Delete"))));
        Add(Loc.T("Switch"), Loc.F("{0} × {1} · knob {2}", Design.ControlSwitchWidth, Design.ControlSwitchHeight, Design.ControlSwitchKnob),
            Row(new ToggleSwitch { Style = StyleOf("SwitchStyle"), IsOn = true }, new ToggleSwitch { Style = StyleOf("SwitchStyle") }));
        Add(Loc.T("Check box and radio button"), Loc.F("Diameter {0} · accent when on", Design.ControlCheckboxSize),
            Row(new CheckBox { IsChecked = true, MinWidth = 0 }, new CheckBox { MinWidth = 0 },
                new RadioButton { IsChecked = true, MinWidth = 0, GroupName = "designradio" }, new RadioButton { MinWidth = 0, GroupName = "designradio" }));
        Add(Loc.T("Slider"), Loc.F("Track {0} · knob {1}", Design.ControlSliderTrack, Design.ControlSliderKnob),
            new Slider { Style = StyleOf("SliderStyle"), Value = 60, MaxWidth = 240, Margin = new Thickness(-10, 0, 0, 0) });
        var segments = new SegmentTrack();
        foreach (var (label, on) in new[] { (Loc.T("Day"), false), (Loc.T("Week"), true), (Loc.T("Month"), false) })
            segments.Children.Add(new RadioButton { GroupName = "designsegment", Content = label, IsChecked = on, Style = StyleOf("SegmentStyle") });
        Add(Loc.T("Segmented control"), Loc.F("Height {0} · thumb {1}", Design.ControlSegmentHeight, Design.ControlSegmentThumb), segments);
        var picker = new ComboBox { Width = 132 };
        foreach (string item in new[] { Loc.T("Name"), Loc.T("Date"), Loc.T("Size") }) picker.Items.Add(item);
        picker.SelectedIndex = 0;
        var menu = new MenuFlyout();
        foreach (string item in new[] { Loc.T("Open"), Loc.T("Rename") }) menu.Items.Add(new MenuFlyoutItem { Text = item });
        menu.Items.Add(new MenuFlyoutSeparator());
        menu.Items.Add(new MenuFlyoutItem { Text = Loc.T("Delete") });
        var more = IconButton(Icon.Dots, Loc.T("More"));
        more.Flyout = menu;
        Add(Loc.T("Menu"), Loc.F("Radius {0} · padding {1} · items {2}", Design.ControlMenuRadius, Design.ControlMenuPad, Design.ControlMenuItem),
            Row(picker, more));
        var tip = IconButton(Icon.InfoCircle, Loc.T("Tooltips are capsules"));
        Add(Loc.T("Tooltip"), Loc.F("Height {0} · appears after {1} ms", Design.ControlTooltipHeight, Design.ControlTooltipDelay), tip);
        Add(Loc.T("Field"), Loc.F("Height {0} · capsule · accent border on focus", Design.ControlFieldHeight),
            new TextBox
            {
                Style = StyleOf("SearchFieldStyle"),
                PlaceholderText = Loc.T("Search"),
                MaxWidth = 240,
                HorizontalAlignment = HorizontalAlignment.Stretch,
            });

        // Badge: count (red / 99+), dot, and status dots (green / orange / faint).
        static Border CountBadge(string text, string brushKey) => new()
        {
            MinWidth = Design.ControlBadgeHeight,
            Height = Design.ControlBadgeHeight,
            Padding = new Thickness(text.Length > 1 ? Design.ControlBadgePadX : 0, 0, text.Length > 1 ? Design.ControlBadgePadX : 0, 0),
            CornerRadius = new CornerRadius(Design.ControlBadgeHeight / 2),
            Background = Tokens.Brush(brushKey),
            VerticalAlignment = VerticalAlignment.Center,
            Child = new TextBlock
            {
                Text = text,
                FontSize = Design.TypeCaption,
                FontFamily = (FontFamily)Application.Current.Resources["TitleFont"],
                Foreground = Tokens.Brush("OnAccentBrush"),
                HorizontalAlignment = HorizontalAlignment.Center,
                VerticalAlignment = VerticalAlignment.Center,
            },
        };
        Add(Loc.T("Badge"), Loc.F("Count {0} · dot {1} · status {2}", Design.ControlBadgeHeight, Design.ControlBadgeDot, Design.ControlBadgeStatusDot),
            Row(CountBadge("3", "RedBrush"), CountBadge("99+", "AccentBrush"),
                new Ellipse { Width = Design.ControlBadgeDot, Height = Design.ControlBadgeDot, Fill = Tokens.Brush("AccentBrush") },
                new Ellipse { Width = Design.ControlBadgeStatusDot, Height = Design.ControlBadgeStatusDot, Fill = Tokens.Brush("GreenBrush") },
                new Ellipse { Width = Design.ControlBadgeStatusDot, Height = Design.ControlBadgeStatusDot, Fill = Tokens.Brush("OrangeBrush") },
                new Ellipse { Width = Design.ControlBadgeStatusDot, Height = Design.ControlBadgeStatusDot, Fill = Tokens.Brush("InkTertiaryBrush") }));

        // Tag: display-only capsule (default + accent).
        var tagDefault = new Border { Style = StyleOf("TagStyle"), Child = new TextBlock { Text = "1/2", Style = StyleOf("TagTextStyle") } };
        var tagAccent = new Border
        {
            Style = StyleOf("TagStyle"),
            Background = Tokens.Brush("AccentBrush"),
            Child = new TextBlock { Text = Loc.T("New"), Style = StyleOf("TagTextStyle"), Foreground = Tokens.Brush("OnAccentBrush") },
        };
        Add(Loc.T("Tag"), Loc.F("Height {0} · padding {1} · display only", Design.ControlTagHeight, Design.ControlTagPadX), Row(tagDefault, tagAccent));

        // Keyboard shortcut: keycap pills + description.
        var keycaps = new StackPanel { Orientation = Orientation.Horizontal, Spacing = Design.SpaceXs, VerticalAlignment = VerticalAlignment.Center };
        foreach (string key in new[] { "Ctrl", "Space" })
            keycaps.Children.Add(new Border { Style = StyleOf("KeycapStyle"), Child = new TextBlock { Text = key, Style = StyleOf("KeycapTextStyle") } });
        Add(Loc.T("Keyboard shortcut"),
            Loc.F("Height {0} · padding {1} · radius {2}", Design.ControlKeycapHeight, Design.ControlKeycapPadX, Design.ControlKeycapRadius),
            Row(keycaps, Text(Loc.T("Open"), "FootnoteStyle")));

        // Avatar: 24 inline and 32 standard.
        static Border Avatar(double size, string initial) => new()
        {
            Width = size,
            Height = size,
            CornerRadius = new CornerRadius(size / 2),
            Background = Tokens.Brush("AccentBrush"),
            Child = new TextBlock
            {
                Text = initial,
                FontSize = size * 0.45,
                FontFamily = (FontFamily)Application.Current.Resources["TitleFont"],
                Foreground = Tokens.Brush("OnAccentBrush"),
                HorizontalAlignment = HorizontalAlignment.Center,
                VerticalAlignment = VerticalAlignment.Center,
            },
        };
        Add(Loc.T("Avatar"), Loc.F("{0} inline · {1} in bars and cards", Design.ControlAvatarSmall, Design.ControlAvatarStandard),
            Row(Avatar(Design.ControlAvatarSmall, "A"), Avatar(Design.ControlAvatarStandard, "A")));

        // Swatch: interactive 24 disc with 32 hit area and 32 selection ring.
        var swatchRow = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 4, VerticalAlignment = VerticalAlignment.Center };
        var swatchRings = new List<Ellipse>();
        foreach (var (col, idx) in new[] { (Design.ColorAccent, 0), (Design.ColorOrange, 1), (Design.ColorGreen, 2) })
        {
            var ring = new Ellipse
            {
                Width = Design.ControlSwatchRing,
                Height = Design.ControlSwatchRing,
                Stroke = Tokens.Brush("AccentBrush"),
                StrokeThickness = Design.ControlSwatchRingStroke,
                Opacity = idx == 0 ? 1 : 0,
                OpacityTransition = new ScalarTransition { Duration = TimeSpan.FromMilliseconds(160) },
            };
            swatchRings.Add(ring);
            var disc = new Ellipse
            {
                Width = Design.ControlSwatchSize,
                Height = Design.ControlSwatchSize,
                Fill = new SolidColorBrush(PanelInk.FromArgb(col)),
                Stroke = Tokens.Brush("CardStrokeBrush"),
                StrokeThickness = 1,
            };
            var sb = new Button
            {
                Style = StyleOf("SwatchButtonStyle"),
                Content = new Grid { Width = Design.ControlSwatchRing, Height = Design.ControlSwatchRing, Children = { disc, ring } },
            };
            int picked = idx;
            sb.Click += (_, _) => { for (int j = 0; j < swatchRings.Count; j++) swatchRings[j].Opacity = j == picked ? 1 : 0; };
            swatchRow.Children.Add(sb);
        }
        Add(Loc.T("Swatch"),
            Loc.F("Disc {0} · ring {1} · stroke {2}", Design.ControlSwatchSize, Design.ControlSwatchRing, Design.ControlSwatchRingStroke),
            swatchRow);

        // Add tile: dashed border + centered plus.
        var addTile = new Grid { Width = 40, Height = 40, HorizontalAlignment = HorizontalAlignment.Left };
        addTile.Children.Add(new Rectangle
        {
            Width = 40,
            Height = 40,
            RadiusX = Design.RadiusM,
            RadiusY = Design.RadiusM,
            Stroke = Tokens.Brush("SeparatorBrush"),
            StrokeThickness = 1,
            StrokeDashArray = [4, 3],
        });
        addTile.Children.Add(new IconView { Icon = Icon.Plus, Size = IconSize.Lg, Foreground = Tokens.Brush("InkSecondaryBrush") });
        Add(Loc.T("Add tile"), Loc.F("Dashed border · {0} plus · shrinks to {1}", Design.IconLgBox, Design.ControlPressTile), addTile);

        // Activity indicator: 16 inline spinner + 4 capsule progress track.
        var barTrack = new Grid { Width = 120, Height = Design.ControlSliderTrack, VerticalAlignment = VerticalAlignment.Center };
        barTrack.Children.Add(new Border { CornerRadius = new CornerRadius(Design.ControlSliderTrack / 2), Background = Tokens.Brush("FillBrush") });
        barTrack.Children.Add(new Border
        {
            Width = 72,
            HorizontalAlignment = HorizontalAlignment.Left,
            CornerRadius = new CornerRadius(Design.ControlSliderTrack / 2),
            Background = Tokens.Brush("AccentBrush"),
        });
        Add(Loc.T("Activity indicator"),
            Loc.F("Spinner {0} after {1} ms · progress track {2}", Design.ControlActivitySmall, Design.ControlActivityDelay, Design.ControlSliderTrack),
            Row(new ProgressRing { Style = StyleOf("ActivityRingStyle"), IsActive = true }, barTrack));

        // Empty state specimen: centered vertical stack (32 icon box, title, note, 8 gap), scaled to fit the cell.
        var emptyIconBox = new Grid
        {
            Width = Design.ControlEmptyIcon,
            Height = Design.ControlEmptyIcon,
            HorizontalAlignment = HorizontalAlignment.Center,
            Children = { new IconView { Icon = Icon.AppWindow, Size = IconSize.Xl, Foreground = Tokens.Brush("InkTertiaryBrush") } },
        };
        var emptyStack = new StackPanel
        {
            Spacing = Design.ControlEmptyGap,
            HorizontalAlignment = HorizontalAlignment.Center,
            Children =
            {
                emptyIconBox,
                Text(Loc.T("No items yet"), "EmptyTitleStyle"),
                Text(Loc.T("Add something to get started."), "EmptyNoteStyle"),
            },
        };
        var emptySample = new Viewbox
        {
            MaxHeight = 64,
            Stretch = Stretch.Uniform,
            StretchDirection = StretchDirection.DownOnly,
            HorizontalAlignment = HorizontalAlignment.Left,
            Child = emptyStack,
        };
        Add(Loc.T("Empty state"), Loc.F("Centered · {0} icon · no accent", Design.ControlEmptyIcon), emptySample);

        // Live triggers for Banner and Dialog.
        var showBanner = new Button { Content = Loc.T("Show banner") };
        showBanner.Click += (_, _) => ShowMessage(InfoBarSeverity.Success, Loc.T("Saved"), Loc.T("Changes have been applied."));
        var openDialog = new Button { Content = Loc.T("Open dialog") };
        openDialog.Click += async (_, _) => await AskAsync(new ContentDialog
        {
            Title = Loc.T("Dialog"),
            Content = Loc.T("Dialogs confirm an action or ask for a choice before continuing."),
            PrimaryButtonText = Loc.T("Confirm"),
            CloseButtonText = Loc.T("Cancel"),
            DefaultButton = ContentDialogButton.Primary,
        });
        Add(Loc.T("Banner and dialog"),
            Loc.F("Banner R{0} · dialog {1}–{2} R{3}",
                Design.ControlBannerRadius, Design.ControlDialogMinWidth, Design.ControlDialogMaxWidth, Design.ControlDialogRadius),
            Row(showBanner, openDialog));
        return Card(grid);
    }

    // ---- The numbers behind them ----

    private static StackPanel IconDetails() => Section(Loc.T("Icon boxes"),
        Loc.T("Icons are drawn on a 24 grid with paths within 3–21. In each box the grid scales by k = (live area − stroke) / 18: a full-span path and its stroke fill the live area. The stroke matches the weight of the text beside it."),
        Table([Loc.T("Icon box"), Loc.T("Live area"), Loc.T("Square · circle"), Loc.T("Stroke"), Loc.T("Used for")], [0.7, 0.7, 1.0, 0.6, 2.2],
            IconBoxes.Select(b => new[] { b.Box.ToString(), b.Live.ToString(), $"{b.Square} × {b.Square} · Ø{b.Circle}", b.Stroke.ToString(), b.Use })));

    private static StackPanel ControlDetails() => Section(Loc.T("Controls"),
        Loc.T("Each control is defined once; the native panels and these settings implement the same definition. Interface code combines controls and never draws its own."),
        Table([Loc.T("Control"), Loc.T("Size", "spec"), Loc.T("Rule")], [0.9, 1.6, 2.0],
        [
            [Loc.T("Button"),
                Loc.F("Height {0} (small {1}) · padding {2}", Design.ControlButtonHeight, Design.ControlButtonHeightSmall, Design.ControlButtonPadX),
                Loc.T("Capsule; Plain, Tinted, or Accent for the one main action")],
            [Loc.T("Icon button"), $"{Design.ControlIconButtonSmall} / {Design.ControlIconButtonStandard} / {Design.ControlIconButtonLarge}",
                Loc.T("Circle; close buttons are never red")],
            [Loc.T("Switch"),
                Loc.F("{0} × {1} · knob {2} · inset {3}",
                    Design.ControlSwitchWidth, Design.ControlSwitchHeight, Design.ControlSwitchKnob, Design.ControlSwitchInset),
                Loc.T("On: accent track; the knob slides with a slight overshoot")],
            [Loc.T("Check box"), Loc.F("Diameter {0}", Design.ControlCheckboxSize),
                Loc.T("For multiple choice; checked is an accent fill with a white check")],
            [Loc.T("Radio button"), Loc.F("Diameter {0} · dot {1}", Design.ControlRadioSize, Design.ControlRadioDot),
                Loc.T("One of a few; picked is an accent fill with a white dot")],
            [Loc.T("Slider"), Loc.F("Track {0} · knob {1} · hit area +{2}", Design.ControlSliderTrack, Design.ControlSliderKnob, Design.ControlSliderHitPad),
                Loc.T("Filled part: Text on glass, accent on solid surfaces")],
            [Loc.T("Field"), Loc.F("Height {0} (large {1}) · caret {2}", Design.ControlFieldHeight, Design.ControlFieldHeightLarge, Design.ControlFieldCaret),
                Loc.T("Capsule; focus turns the outline accent")],
            [Loc.T("Row"), Loc.F("Leading column {0} · text {1} after it", Design.ControlRowLead, Design.ControlRowTextGap),
                Loc.T("The plate's radius comes from the container")],
            [Loc.T("Chip"), Loc.F("Height {0} · padding {1}", Design.ControlChipHeight, Design.ControlChipPadX),
                Loc.T("Selected: accent fill, white text")],
            [Loc.T("Segmented control"), Loc.F("Height {0} · thumb {1}", Design.ControlSegmentHeight, Design.ControlSegmentThumb),
                Loc.T("The thumb glides to the chosen segment")],
            [Loc.T("Page dots"), Loc.F("Diameter {0} · step {1}", Design.ControlDotsSize, Design.ControlDotsStep),
                Loc.T("From Track to Text by distance from the current page")],
            [Loc.T("Menu"), Loc.F("Radius {0} · padding {1} · items {2} · width {3}–{4}", Design.ControlMenuRadius, Design.ControlMenuPad,
                Design.ControlMenuItem, Design.ControlMenuMinWidth, Design.ControlMenuMaxWidth),
                Loc.T("Context menus, dropdowns and pop-up menus are one control; checks at the trailing end")],
            [Loc.T("Tooltip"), Loc.F("Height {0} · padding {1}", Design.ControlTooltipHeight, Design.ControlTooltipPadX),
                Loc.T("Footnote capsule, after a 450 ms hover")],
            [Loc.T("Scrollbar"), Loc.F("Width {0}, {1} on hover", Design.ControlScrollbarWidth, Design.ControlScrollbarWidthHot),
                Loc.T("Shown while scrolling or hovered, fades 0.45 s after")],
            [Loc.T("Card"), Loc.F("Radius {0} · padding {1}", Design.ControlCardRadius, Design.ControlCardPad),
                Loc.T("Padding 8 when a button or block sits in a corner")],
            [Loc.T("Grouped list"), Loc.F("Row {0} · padding {1} · lead {2}", Design.RowL, Design.SpaceL, Design.TargetM),
                Loc.T("Rows in one card; 1 divider aligned with text")],
            [Loc.T("Ring"), Loc.F("Stroke = radius × {0}", Design.ControlRingStrokeRatio),
                Loc.T("Track ring with clockwise fill; Smooth spring")],
            [Loc.T("Badge"), Loc.F("Count {0} · dot {1} · status {2}", Design.ControlBadgeHeight, Design.ControlBadgeDot, Design.ControlBadgeStatusDot),
                Loc.T("Red for app alerts, accent for Atrium, max 99+")],
            [Loc.T("Tag"), Loc.F("Height {0} · padding {1}", Design.ControlTagHeight, Design.ControlTagPadX),
                Loc.T("Display-only capsule; interactive items use Chip")],
            [Loc.T("Keyboard shortcut"),
                Loc.F("Height {0} · padding {1} · radius {2}", Design.ControlKeycapHeight, Design.ControlKeycapPadX, Design.ControlKeycapRadius),
                Loc.T("Footnote keycaps spaced by 4")],
            [Loc.T("Avatar"), Loc.F("{0} / {1}", Design.ControlAvatarSmall, Design.ControlAvatarStandard),
                Loc.T("Circle; accent with initial when no photo")],
            [Loc.T("Swatch"), Loc.F("Disc {0} · hit {1} · ring {2}", Design.ControlSwatchSize, Design.ControlSwatchRing, Design.ControlSwatchRingStroke),
                Loc.T("2 accent ring when chosen; plus for custom")],
            [Loc.T("Add tile"), Loc.F("Dashed 4 / 3 · {0} plus", Design.IconLgBox),
                Loc.T("Matches sibling tiles; shrinks to 0.92 when pressed")],
            [Loc.T("Disclosure"), Loc.F("Chevron {0} · {1} ms Ease Out", Design.IconSmBox, Design.ControlDisclosureDuration),
                Loc.T("Chevron rotates 180° as height and opacity animate")],
            [Loc.T("Activity indicator"),
                Loc.F("Spinner {0} / {1} / {2} · track {3}",
                    Design.ControlActivitySmall, Design.ControlActivityStandard, Design.ControlActivityLarge, Design.ControlSliderTrack),
                Loc.T("Spinner fades in after 150 ms; bar when progress is known")],
            [Loc.T("Empty state"), Loc.F("Icon {0} · gap {1} · margin {2}", Design.ControlEmptyIcon, Design.ControlEmptyGap, Design.ControlEmptyPad),
                Loc.T("Centered with no accent colour")],
            [Loc.T("Banner"),
                Loc.F("Radius {0} · max width {1} · {2} s", Design.ControlBannerRadius, Design.ControlBannerMaxWidth, Design.ControlBannerDismiss / 1000),
                Loc.T("Info and success auto-dismiss; warning and error stay")],
            [Loc.T("Dialog"),
                Loc.F("Width {0}–{1} · radius {2} · padding {3}",
                    Design.ControlDialogMinWidth, Design.ControlDialogMaxWidth, Design.ControlDialogRadius, Design.ControlDialogPad),
                Loc.T("32% black backdrop; one accent primary button")],
        ]));

    private static StackPanel StateDetails() => Section(Loc.T("States"),
        Loc.T("Every interactive element uses one set of states. With several at once: disabled, dragging, pressed, selected, then hover."),
        Table([Loc.T("State"), Loc.T("Appearance"), Loc.T("Transition")], [0.8, 2.6, 1.2],
        [
            [Loc.T("Hover"), Loc.T("The plate shows Hover (light ink 20%, dark ink 10%); cards show Card Hover"), Loc.T("Approach 20/s in, 11/s out")],
            [Loc.T("Pressed"), Loc.T("The plate deepens to Press (28%, 16%)"), Loc.T("Approach 30/s")],
            [Loc.T("Selected, on"), Loc.T("The accent colour, with white content"), Loc.T("Ease Out")],
            [Loc.T("Disabled", "state"), Loc.T("Text and icons in Faint; no hover or press"), "—"],
            [Loc.T("Keyboard focus"), Loc.T("A 1 accent outline concentric with the control, lined with 1 of the page colour"), "—"],
            [Loc.T("Dragging"), Loc.T("Scales to 1.08 and follows the pointer, with a deeper shadow"), Loc.T("Approach 22/s")],
        ]));

    private static StackPanel LayerDetails() => Section(Loc.T("Layers", "design"),
        Loc.T("Seven layers from bottom to top; an upper layer may cover a lower one, never the reverse."),
        Table([Loc.T("Layer"), Loc.T("Contents"), Loc.T("Rule")], [0.7, 1.8, 2.0],
        [
            [Loc.T("Desktop"), Loc.T("Wallpaper, widgets"), Loc.T("Below every app window")],
            [Loc.T("Windows", "layer"), Loc.T("App windows"), "—"],
            [Loc.T("Side"), Loc.T("Stage Manager"), Loc.T("Above windows; steps aside for a maximized window")],
            [Loc.T("Bars"), Loc.T("Menu bar, taskbar"), Loc.T("Above windows; steps aside for full-screen apps and games")],
            [Loc.T("Panels"), Loc.T("Popups, notifications, window previews, Launchpad, Spotlight"), Loc.T("Above the bars, from a bar or the screen centre")],
            [Loc.T("Tips"), Loc.T("Context menus, name bubbles, tooltips"), Loc.T("Above panels, following the pointer or their element")],
            [Loc.T("Motion", "layer"), Loc.T("Dragged elements, windows in flight"), Loc.T("Only while animating")],
        ]));

    private static StackPanel ShadowDetails() => Section(Loc.T("Shadow"),
        Loc.T("One shadow for all glass: offset 0.16 h, decay 0.34 h, gone at h. Shadows only mean elevation, never selection or grouping."),
        Table([Loc.T("Element"), Loc.T("Elevation h")], [2.0, 2.6],
        [
            [Loc.T("Tooltip"), "6"],
            [Loc.T("Small button on a panel"), "8"],
            [Loc.T("Popups, notifications, Stage Manager"), "12"],
            [Loc.T("Widgets"), "14"],
        ]));
}
