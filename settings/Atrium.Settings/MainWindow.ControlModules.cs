using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Shapes;

namespace Atrium.Settings;

// The control centre's optional modules (controlRows, ControlRows.cs), row by row: each row's layout picked
// from five, then each place clicked for what goes there (a round place shows a module as a round button,
// the others as a tile); rows move up and down, go, and come (at most ControlRows.MaxRows).
public sealed partial class MainWindow
{
    // ControlCenter's kSpecs (native/core/ui/control_modules.cpp).
    private static Icon ModuleIcon(string id) => id switch
    {
        "stage" => Icon.WindowStack,
        "energysaver" => Icon.Leaf,
        "darkmode" => Icon.Moon,
        "hotspot" => Icon.AccessPoint,
        "dnd" => Icon.BellOff,
        "airplane" => Icon.Plane,
        "hideicons" => Icon.EyeOff,
        "screenshot" => Icon.Scissors,
        "record" => Icon.Record,
        "calculator" => Icon.Calculator,
        "settings" => Icon.Settings,
        _ => Icon.AccessPoint,
    };

    private static string ModuleTitle(string id) => id switch
    {
        "stage" => "Stage Manager",
        "energysaver" => "Energy saver",
        "darkmode" => "Dark mode",
        "hotspot" => "Mobile hotspot",
        "dnd" => "Do Not Disturb",
        "airplane" => "Airplane mode",
        "hideicons" => "Hide desktop icons",
        "screenshot" => "Screenshot",
        "record" => "Screen recording",
        "calculator" => "Calculator",
        "settings" => "Settings",
        _ => "Mobile hotspot",
    };

    // What an action's tile says under its name (ActionNote in control_modules.cpp).
    private static string ModuleNote(string id) => id switch
    {
        "screenshot" => "Snip part of the screen",
        "record" => "Record the screen",
        "calculator" => "Open Calculator",
        _ => "Open Windows Settings",
    };

    private static string LayoutName(string layout) => layout switch
    {
        "wide" => "One wide tile",
        "pair" => "Two tiles",
        "left" => "A tile and two buttons",
        "right" => "Two buttons and a tile",
        _ => "Four round buttons",
    };

    private const double SlotH = 56, CellGap = 10;

    private void BuildModuleGallery() => RefreshModuleGallery();

    private void RefreshModuleGallery()
    {
        var rows = CurrentSettings.ControlRows;
        ModuleGallery.Children.Clear();
        for (int i = 0; i < rows.Count; i++)
            ModuleGallery.Children.Add(RowCard(i, ControlRows.Parse(rows[i])));
        var add = new Button
        {
            Content = new StackPanel
            {
                Orientation = Orientation.Horizontal,
                Spacing = 8,
                Children = { new IconView { Icon = Icon.Plus, Size = IconSize.Sm }, new TextBlock { Text = Loc.T("Add a row") } },
            },
            CornerRadius = new CornerRadius(16),
            Padding = new Thickness(16, 8, 16, 8),
            IsEnabled = rows.Count < ControlRows.MaxRows,
        };
        add.Click += (_, _) => EditRows(r => r.Add("pair:,"));
        ModuleGallery.Children.Add(add);
    }

    // A change to the rows: kept normal, sent, the editor drawn again.
    private void EditRows(Action<List<string>> edit)
    {
        var rows = new List<string>(CurrentSettings.ControlRows);
        edit(rows);
        CurrentSettings.ControlRows = ControlRows.Normalize(rows);
        Changed();
        RefreshModuleGallery();
    }

    private Border RowCard(int index, ControlRow row)
    {
        var head = new Grid { ColumnSpacing = 8 };
        head.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        head.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        var layouts = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
        foreach (string layout in ControlRows.Layouts) layouts.Children.Add(LayoutButton(index, row, layout));
        head.Children.Add(layouts);
        // The list rows' three buttons (the taskbar's apps, the folder stacks): up, down, remove.
        var tools = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            Spacing = Design.SpaceXs,
            HorizontalAlignment = HorizontalAlignment.Right,
            VerticalAlignment = VerticalAlignment.Center,
        };
        int count = CurrentSettings.ControlRows.Count;
        tools.Children.Add(RowTool(Icon.ChevronUp, "Move up", index > 0, () => EditRows(r => (r[index - 1], r[index]) = (r[index], r[index - 1]))));
        tools.Children.Add(RowTool(Icon.ChevronDown, "Move down", index + 1 < count, () => EditRows(r => (r[index + 1], r[index]) = (r[index], r[index + 1]))));
        tools.Children.Add(RowTool(Icon.X, "Remove this row", true, () => EditRows(r => r.RemoveAt(index))));
        Grid.SetColumn(tools, 1);
        head.Children.Add(tools);

        var places = new Grid { ColumnSpacing = CellGap, Height = SlotH };
        for (int c = 0; c < 4; c++) places.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        var forms = ControlRows.Forms(row.Layout);
        int cell = 0;
        for (int s = 0; s < forms.Length; s++)
        {
            var place = PlaceButton(index, s, forms[s], s < row.Slots.Length ? row.Slots[s] : "");
            int span = forms[s] == ModuleForm.Wide ? 4 : forms[s] == ModuleForm.Tile ? 2 : 1;
            Grid.SetColumn(place, cell);
            Grid.SetColumnSpan(place, span);
            places.Children.Add(place);
            cell += span;
        }
        return new Border
        {
            Background = Tokens.Brush("CardBrush"),
            BorderBrush = Tokens.Brush("CardStrokeBrush"),
            BorderThickness = new Thickness(1),
            CornerRadius = new CornerRadius(24), // the dropdown's: 1 + 7 to the 16 of the buttons and places in its corners
            Padding = new Thickness(7),
            Child = new StackPanel { Spacing = 12, Children = { head, places } },
        };
    }

    private static Button RowTool(Icon icon, string name, bool enabled, Action click)
    {
        var b = new Button
        {
            Style = (Style)Application.Current.Resources["IconButtonStyle"],
            Content = new IconView { Icon = icon, Size = IconSize.Sm },
            IsEnabled = enabled,
        };
        ToolTipService.SetToolTip(b, Loc.T(name));
        AutomationProperties.SetName(b, Loc.T(name));
        b.Click += (_, _) => click();
        return b;
    }

    // A layout's picture: its places on a strip of four cells.
    private Button LayoutButton(int index, ControlRow row, string layout)
    {
        bool current = row.Layout == layout;
        var strip = new Grid { ColumnSpacing = 2, Width = 40, Height = 12 };
        for (int c = 0; c < 4; c++) strip.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        int cell = 0;
        foreach (var form in ControlRows.Forms(layout))
        {
            int span = form == ModuleForm.Wide ? 4 : form == ModuleForm.Tile ? 2 : 1;
            FrameworkElement mark = form == ModuleForm.Circle
                ? new Ellipse { Width = 9, Height = 9, Fill = Tokens.Brush(current ? "AccentBrush" : "InkSecondaryBrush") }
                : new Rectangle { Height = 9, RadiusX = 4.5, RadiusY = 4.5, Fill = Tokens.Brush(current ? "AccentBrush" : "InkSecondaryBrush") };
            Grid.SetColumn(mark, cell);
            Grid.SetColumnSpan(mark, span);
            strip.Children.Add(mark);
            cell += span;
        }
        var b = new Button
        {
            Content = strip,
            Padding = new Thickness(8, 8, 8, 8),
            CornerRadius = new CornerRadius(16),
            Background = Tokens.Brush(current ? "SegmentSelectedBrush" : "TransparentBrush"),
            BorderBrush = Tokens.Brush(current ? "AccentBrush" : "CardStrokeBrush"),
            BorderThickness = new Thickness(current ? 1.5 : 1),
        };
        ToolTipService.SetToolTip(b, Loc.T(LayoutName(layout)));
        AutomationProperties.SetName(b, Loc.T(LayoutName(layout)));
        // Another layout keeps the row's modules in their order, as many as it has places for.
        b.Click += (_, _) => EditRows(r =>
        {
            var ids = row.Slots.Where(id => id.Length > 0).ToList();
            string[] slots = [.. Enumerable.Range(0, ControlRows.Forms(layout).Length).Select(i => i < ids.Count ? ids[i] : "")];
            r[index] = new ControlRow(layout, slots).Text;
        });
        return b;
    }

    // A place: the module in it (a round button's symbol, or a tile's symbol and name), or a dashed outline to fill.
    private Button PlaceButton(int index, int slot, ModuleForm form, string id)
    {
        bool round = form == ModuleForm.Circle, empty = id.Length == 0;
        FrameworkElement face;
        if (empty)
        {
            Shape outline = round
                ? new Ellipse { Width = SlotH, Height = SlotH }
                : new Rectangle { RadiusX = 16, RadiusY = 16, HorizontalAlignment = HorizontalAlignment.Stretch };
            outline.Stroke = Tokens.Brush("InkSecondaryBrush");
            outline.StrokeThickness = 1.2;
            outline.StrokeDashArray = [4, 3];
            face = new Grid
            {
                Children = { outline, new IconView { Icon = Icon.Plus, Size = IconSize.Sm, Foreground = Tokens.Brush("InkSecondaryBrush") } },
            };
        }
        else if (round)
        {
            face = new Grid
            {
                Width = SlotH,
                Height = SlotH,
                Children =
                {
                    new Ellipse { Fill = Tokens.Brush("FillBrush") },
                    new IconView { Icon = ModuleIcon(id), Size = IconSize.Md },
                },
            };
        }
        else
        {
            face = new Border
            {
                Background = Tokens.Brush("FillBrush"),
                CornerRadius = new CornerRadius(16),
                Padding = new Thickness(16, 0, 16, 0),
                Child = new StackPanel
                {
                    Orientation = Orientation.Horizontal,
                    Spacing = 8,
                    VerticalAlignment = VerticalAlignment.Center,
                    Children =
                    {
                        new IconView { Icon = ModuleIcon(id), Size = IconSize.Sm },
                        new TextBlock
                        {
                            Text = Loc.T(ModuleTitle(id)),
                            VerticalAlignment = VerticalAlignment.Center,
                            TextTrimming = TextTrimming.CharacterEllipsis,
                        },
                    },
                },
            };
        }
        var b = new Button
        {
            Content = face,
            Padding = new Thickness(0),
            Background = Tokens.Brush("TransparentBrush"),
            BorderThickness = new Thickness(0),
            CornerRadius = new CornerRadius(round ? SlotH / 2 : 16),
            HorizontalAlignment = round ? HorizontalAlignment.Center : HorizontalAlignment.Stretch,
            HorizontalContentAlignment = HorizontalAlignment.Stretch,
            VerticalContentAlignment = VerticalAlignment.Stretch,
            Height = SlotH,
        };
        string name = empty ? Loc.T("Choose a module") : Loc.T(ModuleTitle(id));
        ToolTipService.SetToolTip(b, name);
        AutomationProperties.SetName(b, name);
        b.Click += (_, _) => PlaceMenu(index, slot, id).ShowAt(b);
        return b;
    }

    // Every module: the one here ticked, those in other places greyed with where they are.
    private Flyout PlaceMenu(int index, int slot, string current)
    {
        var rows = CurrentSettings.ControlRows.Select(ControlRows.Parse).ToList();
        var list = new StackPanel { Spacing = 2, MinWidth = 220 };
        var flyout = new Flyout
        {
            FlyoutPresenterStyle = (Style)Application.Current.Resources["AtriumFlyoutStyle"],
            Content = list,
        };
        Button MakeRow(Icon icon, string text, bool ticked, bool enabled, Action onClick)
        {
            var grid = new Grid { ColumnSpacing = 12 };
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            grid.Children.Add(new IconView { Icon = icon, Size = IconSize.Sm, VerticalAlignment = VerticalAlignment.Center });
            var label = new TextBlock { Text = text, FontSize = 13, VerticalAlignment = VerticalAlignment.Center };
            Grid.SetColumn(label, 1);
            grid.Children.Add(label);
            if (ticked)
            {
                var check = new IconView { Icon = Icon.Check, Size = IconSize.Sm, VerticalAlignment = VerticalAlignment.Center };
                Grid.SetColumn(check, 2);
                grid.Children.Add(check);
            }
            var btn = new Button { Style = (Style)Application.Current.Resources["MenuRowStyle"], Content = grid, IsEnabled = enabled };
            btn.Click += (_, _) =>
            {
                flyout.Hide();
                onClick();
            };
            return btn;
        }
        foreach (string id in BarSettings.ControlModuleIds)
        {
            int where = rows.FindIndex(r => r.Slots.Contains(id));
            string label = where >= 0 && id != current ? Loc.F("{0} (row {1})", Loc.T(ModuleTitle(id)), where + 1) : Loc.T(ModuleTitle(id));
            list.Children.Add(MakeRow(ModuleIcon(id), label, id == current, where < 0 || id == current, () => SetPlace(index, slot, id)));
        }
        if (current.Length > 0)
        {
            list.Children.Add(new Border
            {
                Height = 1,
                Margin = new Thickness(8, 4, 8, 4),
                Background = Tokens.Brush("CardStrokeBrush"),
            });
            list.Children.Add(MakeRow(Icon.X, Loc.T("Clear this place"), false, true, () => SetPlace(index, slot, "")));
        }
        return flyout;
    }

    private void SetPlace(int index, int slot, string id) => EditRows(r =>
    {
        var row = ControlRows.Parse(r[index]);
        string[] slots = [.. row.Slots];
        if (slot < slots.Length) slots[slot] = id;
        r[index] = new ControlRow(row.Layout, slots).Text;
    });
}
