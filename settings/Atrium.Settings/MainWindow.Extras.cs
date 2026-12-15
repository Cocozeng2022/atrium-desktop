using System.Collections.ObjectModel;
using System.Runtime.InteropServices.WindowsRuntime;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using Windows.UI;

namespace Atrium.Settings;

// The pages of the bar's newer entries: the now-playing entry (page 15), the folder stack (page 16),
// Launchpad (page 17) and Spotlight (page 19). Each page is built here when the window first asks
// for it (ExtrasPage, ExtrasSide), its navigation item with it; its controls read the settings each
// time the page shows. The previews are module scenes: the card, and the stack as it opens.
public sealed partial class MainWindow
{
    private const int NowPlayingPage = 15, StacksPage = 16, LaunchpadPage = 17, SpotlightPage = 19;
    private static readonly string[] MotionTags = ["off", "subtle", "normal", "vivid"];
    private static readonly int[] StackMaxima = [8, 12, 16, 24];

    private StackPanel? _npMain, _npSide, _stMain, _stSide, _lpMain, _lpSide, _spMain, _spSide;
    private Border? _npStage, _stStage, _lpStage, _spStage;
    private Canvas? _npCanvas, _stCanvas, _lpCanvas, _spCanvas;
    private ModuleScene? _npScene, _stScene, _lpScene, _spScene;
    private ToggleTile? _npMenuBarSwitch, _spMenuBarSwitch; // MenuBarToggle
    private ToggleTile? _spTaskbarSwitch;
    private ToggleTile? _lpSwitch, _launchpadSwitch, _lpHideLabelsSwitch, _npSwitch, _npPausedSwitch, _stSwitch, _spSwitch, _spEnhancedSwitch;
    private TextBlock? _spEnhancedState;
    private Button? _spEnhancedUpdate;
    private bool _spEnhancedBusy;
    private SegmentTrack? _lpLayout, _lpMaterial, _lpShortcut, _npMotion, _npRhythm, _stLayout, _stMax, _spShortcut;
    private StackItemsGroup? _stFoldersGroup, _stFilesGroup;
    private readonly ObservableCollection<StackItemVm> _stFolderVms = [];
    private readonly ObservableCollection<StackItemVm> _stFileVms = [];
    private readonly Dictionary<string, ImageSource?> _stackIconCache = new(StringComparer.OrdinalIgnoreCase);

    private StackPanel ExtrasPage(int page)
    {
        BuildExtras();
        return page switch { NowPlayingPage => _npMain!, StacksPage => _stMain!, SpotlightPage => _spMain!, _ => _lpMain! };
    }

    private StackPanel ExtrasSide(int page)
    {
        BuildExtras();
        return page switch { NowPlayingPage => _npSide!, StacksPage => _stSide!, SpotlightPage => _spSide!, _ => _lpSide! };
    }

    private ModuleScene? ExtrasScene(int page) => page switch
    {
        NowPlayingPage => _npScene ??= new NowPlayingScene(this, _npStage!, _npCanvas!),
        StacksPage => _stScene ??= new StacksScene(this, _stStage!, _stCanvas!),
        LaunchpadPage => _lpScene ??= new LaunchpadScene(this, _lpStage!, _lpCanvas!),
        SpotlightPage => _spScene ??= new SpotlightScene(this, _spStage!, _spCanvas!),
        _ => null,
    };

    // The bar pages' scenes and these pages' (Scenes in MainWindow.Modules.cs).
    private IEnumerable<ModuleScene> WithExtras(ModuleScene?[] scenes) =>
        scenes.Append(_npScene).Append(_stScene).Append(_lpScene).Append(_spScene).OfType<ModuleScene>();

    // ---- Building ----

    private void BuildExtras()
    {
        if (_npMain != null) return;
        (_npMain, _npStage, _npCanvas) = StagePage();
        (_stMain, _stStage, _stCanvas) = StagePage();
        (_lpMain, _lpStage, _lpCanvas) = StagePage();
        (_spMain, _spStage, _spCanvas) = StagePage();
        int at = CenterStack.Children.IndexOf(MainIme) + 1;
        CenterStack.Children.Insert(at, _spMain);
        CenterStack.Children.Insert(at, _lpMain);
        CenterStack.Children.Insert(at, _stMain);
        CenterStack.Children.Insert(at, _npMain);
        _npSide = BuildNowPlayingSide();
        _stSide = BuildStacksSide();
        _stMain.Children.Add(BuildStacksGroup(isFile: false));
        _stMain.Children.Add(BuildStacksGroup(isFile: true));
        _npMain.Children.Add(BuildPlayers());
        _lpSwitch = Toggle("Launchpad", "Launchpad",
            "Opens every app, page by page, in one large window of glass, as on macOS.", (s, on) => s.Launchpad = on);
        _launchpadSwitch = Toggle("Show on the taskbar", "Show Launchpad on the taskbar", "", (s, on) => s.ShowLaunchpad = on);
        _lpHideLabelsSwitch = Toggle("Hide app names", "Hide app names in Launchpad", "", (s, on) => s.LaunchpadHideLabels = on);
        _lpMaterial = Segments("launchpadmaterial", [("Glass", "bar"), ("Original color", "tint")],
            tag => CurrentSettings.LaunchpadMaterial = tag);
        _lpLayout = Segments("launchpadlayout", [("Windowed", "window"), ("Full-screen", "fullscreen")],
            tag => CurrentSettings.LaunchpadLayout = tag);
        _lpShortcut = ShortcutSegments("launchpadshortcut", [("Alt+`", "alt+backquote"), ("Alt+L", "alt+l"), ("Off", "off")],
            tag => CurrentSettings.LaunchpadShortcut = tag);
        _lpSide = Side("Launchpad", _lpSwitch, _launchpadSwitch, _lpHideLabelsSwitch, Row("Keyboard shortcut", _lpShortcut), Row("Display mode", _lpLayout),
            Row("Material", _lpMaterial));
        InspectorStack.Children.Add(_npSide);
        InspectorStack.Children.Add(_stSide);
        InspectorStack.Children.Add(_lpSide);
        _spSide = BuildSpotlightSide();
        InspectorStack.Children.Add(_spSide);
        // Each page reads the settings as it shows (they may have changed elsewhere since).
        _npSide.RegisterPropertyChangedCallback(UIElement.VisibilityProperty, (_, _) => { if (_npSide.Visibility == Visibility.Visible) LoadExtras(); });
        _stSide.RegisterPropertyChangedCallback(UIElement.VisibilityProperty, (_, _) => { if (_stSide.Visibility == Visibility.Visible) LoadExtras(); });
        AddNavItem(NowPlayingPage, Icon.Music, "Now Playing", "12");
        AddNavItem(StacksPage, Icon.Folder, "File Stacks", "10"); // the bar's order: the stack sits left of the tray
        _lpSide.RegisterPropertyChangedCallback(UIElement.VisibilityProperty, (_, _) => { if (_lpSide.Visibility == Visibility.Visible) LoadExtras(); });
        // Launchpad and Spotlight live under Modules, after Stage Manager.
        AddNavItem(LaunchpadPage, Icon.LayoutGrid, "Launchpad", "5");
        _spSide.RegisterPropertyChangedCallback(UIElement.VisibilityProperty, (_, _) => { if (_spSide.Visibility == Visibility.Visible) LoadExtras(); });
        AddNavItem(SpotlightPage, Icon.Search, "Spotlight", "17");
    }

    private IconView? _spEnhancedIcon;

    private StackPanel BuildSpotlightSide()
    {
        _spSwitch = Toggle("Spotlight", "Spotlight",
            "A field of glass near the top of the screen: type to find apps, Windows' settings and tools, and files.", (s, on) => s.Spotlight = on);
        _spShortcut = ShortcutSegments("spotlightshortcut", [("Alt+Space", "alt+space"), ("Ctrl+Space", "ctrl+space"), ("Off", "off")],
            tag => CurrentSettings.SpotlightShortcut = tag);
        // Not a setting: the service is there or not, and the switch says which.
        _spEnhancedSwitch = new ToggleTile
        {
            Title = Loc.T("Enhanced search"),
            SwitchName = Loc.T("Turn on enhanced search"),
            Flat = true,
            Note =
                Loc.T("Finds files and folders on every local drive by name, as fast as you type. Turning it on asks for administrator permission once, to install a small background service that reads the drives' file tables. Off, Spotlight searches your own folders."),
        };
        _spEnhancedSwitch.Toggled += OnEnhancedSearchToggled;
        // CONTROLS.md inline hint: 16-box icon + Footnote text under the switch.
        _spEnhancedIcon = new IconView
        {
            Icon = Icon.InfoCircle,
            Size = IconSize.Sm,
            Foreground = Tokens.Brush("InkSecondaryBrush"),
            VerticalAlignment = VerticalAlignment.Top,
            Margin = new Thickness(0, 1, 0, 0),
        };
        _spEnhancedState = new TextBlock
        {
            Style = (Style)Application.Current.Resources["FootnoteStyle"],
            Foreground = Tokens.Brush("InkSecondaryBrush"),
            TextWrapping = TextWrapping.Wrap,
        };
        var enhancedHint = new Grid { ColumnSpacing = Design.SpaceS, Margin = new Thickness(4, -4, 4, 4) };
        enhancedHint.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        enhancedHint.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        Grid.SetColumn(_spEnhancedState, 1);
        enhancedHint.Children.Add(_spEnhancedIcon);
        enhancedHint.Children.Add(_spEnhancedState);
        _spEnhancedUpdate = new Button { Content = Loc.T("Update the search service"), Visibility = Visibility.Collapsed, Margin = new Thickness(0, 0, 0, 8) };
        _spEnhancedUpdate.Click += OnEnhancedSearchUpdate;
        // the menu bar's magnifier is on the menu bar's page
        _spTaskbarSwitch = Toggle("Show on the taskbar", "Show on the taskbar", "", (s, on) => s.ShowSpotlight = on);
        _spMenuBarSwitch = MenuBarToggle("spotlight");
        return Side("Spotlight", _spSwitch, _spTaskbarSwitch, _spMenuBarSwitch,
            Row("Keyboard shortcut", _spShortcut), _spEnhancedSwitch, enhancedHint, _spEnhancedUpdate);
    }

    private void SetEnhancedHint(string text, bool error = false)
    {
        if (_spEnhancedState == null) return;
        _spEnhancedState.Text = text;
        var brush = Tokens.Brush(error ? "RedBrush" : "InkSecondaryBrush");
        _spEnhancedState.Foreground = brush;
        _spEnhancedIcon?.Foreground = brush;
    }

    // The switch and its line from the service manager.
    private void ShowEnhancedSearch()
    {
        if (_spEnhancedSwitch == null || _spEnhancedState == null || _spEnhancedBusy) return;
        var state = EnhancedSearch.Query();
        bool was = _loading;
        _loading = true;
        _spEnhancedSwitch.IsOn = state != EnhancedSearch.State.Missing;
        _loading = was;
        string msg = Loc.T(state switch
        {
            EnhancedSearch.State.Running => "On: every local drive is searched.",
            EnhancedSearch.State.Stopped => "Installed, but the service is not running.",
            _ => "Off: Spotlight searches your own folders.",
        });
        bool outdated = EnhancedSearch.Outdated();
        if (outdated) msg = Loc.T("A newer search service came with this Atrium.");
        SetEnhancedHint(msg);
        _spEnhancedUpdate?.Visibility = outdated ? Visibility.Visible : Visibility.Collapsed;
    }

    private async void OnEnhancedSearchUpdate(object sender, RoutedEventArgs e)
    {
        if (_spEnhancedBusy || _spEnhancedState == null || _spEnhancedUpdate == null) return;
        _spEnhancedBusy = true;
        _spEnhancedUpdate.IsEnabled = false;
        SetEnhancedHint(Loc.T("Updating the search service…"));
        string? error;
        try { error = await EnhancedSearch.SetAsync(true); } // --install upgrades in place, keeping the index
        catch (Exception ex) { error = ex.Message; }
        _spEnhancedBusy = false;
        if (_session.Closed) return;
        _spEnhancedUpdate.IsEnabled = true;
        ShowEnhancedSearch();
        if (error != null) SetEnhancedHint(error, error: true);
    }

    private async void OnEnhancedSearchToggled(object sender, RoutedEventArgs e)
    {
        if (_loading || _spEnhancedBusy || _spEnhancedSwitch == null || _spEnhancedState == null) return;
        bool install = _spEnhancedSwitch.IsOn;
        _spEnhancedBusy = true;
        _spEnhancedSwitch.IsEnabled = false;
        SetEnhancedHint(Loc.T(install ? "Installing the search service…" : "Removing the search service…"));
        string? error;
        try { error = await EnhancedSearch.SetAsync(install); }
        catch (Exception ex) { error = ex.Message; }
        _spEnhancedBusy = false;
        if (_session.Closed) return;
        _spEnhancedSwitch.IsEnabled = true;
        ShowEnhancedSearch();
        if (error != null) SetEnhancedHint(error, error: true);
    }

    // A page's picture: a stage the size of the other bar pages', its scene drawn on the canvas.
    private (StackPanel, Border, Canvas) StagePage()
    {
        var canvas = new Canvas { HorizontalAlignment = HorizontalAlignment.Left, VerticalAlignment = VerticalAlignment.Top };
        var stage = new Border
        {
            Height = 520,
            CornerRadius = new CornerRadius(24),
            Background = new SolidColorBrush(PanelInk.FromArgb(Design.ColorStagePlaceholder)),
            Child = new Grid
            {
                Children =
                {
                    canvas,
                    new Border
                    {
                        CornerRadius = new CornerRadius(24), BorderThickness = new Thickness(1),
                        BorderBrush = new SolidColorBrush(Color.FromArgb(0x1F, 0, 0, 0)), IsHitTestVisible = false,
                    },
                },
            },
        };
        stage.SizeChanged += OnModuleStageSizeChanged;
        return (new StackPanel { Visibility = Visibility.Collapsed, Spacing = 8, Children = { stage } }, stage, canvas);
    }

    // Among the features in the navigation, after the item tagged `after`.
    private void AddNavItem(int page, Icon icon, string text, string after)
    {
        string localized = Loc.T(text);
        var item = new ListViewItem
        {
            Tag = page.ToString(System.Globalization.CultureInfo.InvariantCulture),
            Content = new NavLabel { Icon = icon, Text = localized },
        };
        AutomationProperties.SetName(item, localized);
        int index = Nav.Items.IndexOf(Nav.Items.OfType<ListViewItem>().FirstOrDefault(i => i.Tag as string == after));
        Nav.Items.Insert(index < 0 ? Nav.Items.Count : index + 1, item);
    }

    private StackPanel BuildNowPlayingSide()
    {
        _npSwitch = Toggle("Show on the taskbar", "Show now playing",
            "Right of the status entry, while a music or video app is playing. Its five bars move with the sound.", (s, on) => s.ShowNowPlaying = on);
        _npPausedSwitch = Toggle("Keep while paused", "Keep now playing while paused", "", (s, on) => s.NowPlayingShowPaused = on);
        _npMotion = Segments("nowplayingmotion", [("Off", "off"), ("Subtle", "subtle"), ("Standard", "normal"), ("Vivid", "vivid")],
            tag => CurrentSettings.NowPlayingMotion = tag);
        _npRhythm = Segments("nowplayingrhythm", [("Follows the music", "live"), ("Steady animation", "loop")],
            tag => CurrentSettings.NowPlayingRhythm = tag);
        _npMenuBarSwitch = MenuBarToggle("nowplaying");
        return Side("Now Playing", _npSwitch, _npMenuBarSwitch, _npPausedSwitch, Row("Bars' rhythm", _npRhythm), Row("Bars' motion", _npMotion));
    }

    private StackPanel BuildStacksSide()
    {
        _stSwitch = Toggle("Show on the taskbar", "Show file stacks",
            "Left of the tray: a click fans out the folders added here, a click on one opens it.", (s, on) => s.ShowFolderStacks = on);
        _stLayout = Segments("stacklayout", [("Fan", "fan"), ("List", "column")], tag => CurrentSettings.FolderStackLayout = tag);
        var invariant = System.Globalization.CultureInfo.InvariantCulture;
        _stMax = Segments("stackmax", [.. StackMaxima.Select(n => (n.ToString(System.Globalization.CultureInfo.CurrentCulture), n.ToString(invariant)))],
            tag => CurrentSettings.FolderStackMax = int.Parse(tag, System.Globalization.CultureInfo.InvariantCulture));
        return Side("File Stacks", _stSwitch, Row("Opens as", _stLayout), Row("Shows at most", _stMax));
    }

    // The folders and files, under the picture as the taskbar's pinned apps are under theirs: a
    // title with the count and the buttons that add, then the reorderable list in a group.
    private StackItemsGroup BuildStacksGroup(bool isFile)
    {
        var vms = isFile ? _stFileVms : _stFolderVms;
        var group = new StackItemsGroup();
        string title = isFile ? Loc.T("Files") : Loc.T("Folders");
        group.TitleText.Text = title;
        AutomationProperties.SetName(group.ItemsList, title);
        group.AddButton.Content = isFile ? Loc.T("Add files…") : Loc.T("Add folder…");
        group.EmptyTitleText.Text = isFile ? Loc.T("No files yet") : Loc.T("No folders yet");
        group.EmptyNoteText.Text = isFile
            ? Loc.T("Choose documents or other files with Add files….")
            : Loc.T("Choose one with Add folder…, or pick a common folder such as Downloads.");
        if (!isFile)
        {
            var places = new MenuFlyout { Placement = Microsoft.UI.Xaml.Controls.Primitives.FlyoutPlacementMode.BottomEdgeAlignedRight };
            foreach (var (name, path) in KnownStackFolders())
            {
                if (path.Length == 0) continue;
                var item = new MenuFlyoutItem { Text = Loc.T(name) };
                item.Click += (_, _) => AddStackPaths([path], isFile: false);
                places.Items.Add(item);
            }
            group.ExtraButtonHost.Content = new DropDownButton { Content = Loc.T("Common folders"), Flyout = places };
            group.ExtraButtonHost.Visibility = Visibility.Visible;
        }
        group.ItemsList.ItemsSource = vms;
        group.AddClicked += async (_, _) => await PickStackAsync(isFile);
        group.ItemsDragCompleted += (_, _) => OnStackDragCompleted(isFile);
        if (isFile) _stFilesGroup = group;
        else _stFoldersGroup = group;
        return group;
    }

    private static (string Name, string Path)[] KnownStackFolders()
    {
        string home = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
        return
        [
            ("Desktop", Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory)),
            ("Downloads", home.Length > 0 ? Path.Combine(home, "Downloads") : ""),
            ("Documents", Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments)),
            ("Pictures", Environment.GetFolderPath(Environment.SpecialFolder.MyPictures)),
            ("Music", Environment.GetFolderPath(Environment.SpecialFolder.MyMusic)),
        ];
    }

    // ---- The controls ----

    private ToggleTile Toggle(string title, string name, string note, Action<BarSettings, bool> set)
    {
        var tile = new ToggleTile { Title = Loc.T(title), SwitchName = Loc.T(name), Flat = true };
        if (note.Length > 0) tile.Note = Loc.T(note);
        tile.Toggled += (_, _) =>
        {
            if (_loading) return;
            set(CurrentSettings, tile.IsOn);
            Changed();
        };
        return tile;
    }

    private SegmentTrack ShortcutSegments(string group, (string Label, string Tag)[] items, Action<string> set)
    {
        var track = new SegmentTrack();
        var keyStyle = (Style)Application.Current.Resources["KeycapStyle"];
        var keyText = (Style)Application.Current.Resources["KeycapTextStyle"];
        foreach (var (label, tag) in items)
        {
            object content;
            if (label.Contains('+'))
            {
                var keys = new StackPanel { Orientation = Orientation.Horizontal, Spacing = Design.SpaceXs, VerticalAlignment = VerticalAlignment.Center };
                foreach (string part in label.Split('+'))
                    keys.Children.Add(new Border { Style = keyStyle, Child = new TextBlock { Text = part, Style = keyText } });
                content = keys;
            }
            else
            {
                content = Loc.T(label);
            }
            var button = new RadioButton { GroupName = group, Content = content, Tag = tag, Style = (Style)Application.Current.Resources["SegmentStyle"] };
            AutomationProperties.SetName(button, label.Contains('+') ? label : Loc.T(label));
            button.Checked += (_, _) =>
            {
                if (_loading) return;
                set(tag);
                Changed();
            };
            track.Children.Add(button);
        }
        return track;
    }

    private SegmentTrack Segments(string group, (string Label, string Tag)[] items, Action<string> set)
    {
        var track = new SegmentTrack();
        foreach (var (label, tag) in items)
        {
            var button = new RadioButton { GroupName = group, Content = Loc.T(label), Tag = tag, Style = (Style)Application.Current.Resources["SegmentStyle"] };
            button.Checked += (_, _) =>
            {
                if (_loading) return;
                set(tag);
                Changed();
            };
            track.Children.Add(button);
        }
        return track;
    }

    private static void Check(SegmentTrack? track, string tag)
    {
        if (track == null) return;
        foreach (var button in track.Children.OfType<RadioButton>()) button.IsChecked = button.Tag as string == tag;
    }

    private static StackPanel Row(string title, FrameworkElement control) => new()
    {
        Style = (Style)Application.Current.Resources["FlatRowStyle"],
        Children = { new TextBlock { Text = Loc.T(title), Style = (Style)Application.Current.Resources["RowTitleStyle"] }, control },
    };

    private static StackPanel Side(string title, params FrameworkElement[] rows)
    {
        var inner = new StackPanel { Children = { new TextBlock { Text = Loc.T(title), Style = (Style)Application.Current.Resources["SectionStyle"] } } };
        foreach (var row in rows) inner.Children.Add(row);
        return new StackPanel { Style = (Style)Application.Current.Resources["InspectorPageStyle"], Visibility = Visibility.Collapsed, Children = { inner } };
    }

    // The controls from the settings, without counting as an edit.
    private void LoadExtras()
    {
        bool was = _loading;
        _loading = true;
        var s = CurrentSettings;
        _spSwitch?.IsOn = s.Spotlight;
        _spTaskbarSwitch?.IsOn = s.ShowSpotlight;
        Check(_spShortcut, s.SpotlightShortcut is "ctrl+space" or "off" ? s.SpotlightShortcut : "alt+space");
        ShowEnhancedSearch();
        _lpSwitch?.IsOn = s.Launchpad;
        _launchpadSwitch?.IsOn = s.ShowLaunchpad;
        _lpHideLabelsSwitch?.IsOn = s.LaunchpadHideLabels;
        Check(_lpLayout, s.LaunchpadLayout == "fullscreen" ? "fullscreen" : "window");
        Check(_lpShortcut, s.LaunchpadShortcut is "alt+l" or "off" ? s.LaunchpadShortcut : "alt+backquote");
        Check(_lpMaterial, s.LaunchpadMaterial == "tint" ? "tint" : "bar");
        _npSwitch?.IsOn = s.ShowNowPlaying;
        _npPausedSwitch?.IsOn = s.NowPlayingShowPaused;
        Check(_npMotion, MotionTags.Contains(s.NowPlayingMotion) ? s.NowPlayingMotion : "normal");
        Check(_npRhythm, s.NowPlayingRhythm == "loop" ? "loop" : "live");
        RefreshPlayers();
        _stSwitch?.IsOn = s.ShowFolderStacks;
        Check(_stLayout, s.FolderStackLayout == "column" ? "column" : "fan");
        int max = StackMaxima.MinBy(n => Math.Abs(n - s.FolderStackMax));
        Check(_stMax, max.ToString(System.Globalization.CultureInfo.InvariantCulture));
        FillStackList(isFile: false);
        FillStackList(isFile: true);
        _loading = was;
    }

    // ---- The stack's folders and files ----

    private List<string> StackItems(bool isFile) => isFile ? CurrentSettings.FolderStackFiles : CurrentSettings.FolderStacks;

    private ObservableCollection<StackItemVm> StackVms(bool isFile) => isFile ? _stFileVms : _stFolderVms;

    private StackItemsGroup? StackGroup(bool isFile) => isFile ? _stFilesGroup : _stFoldersGroup;

    private void FillStackList(bool isFile)
    {
        var group = StackGroup(isFile);
        if (group == null) return;
        var items = StackItems(isFile);
        var vms = StackVms(isFile);
        if (!vms.Select(v => v.FullPath).SequenceEqual(items))
        {
            vms.Clear();
            foreach (string path in items)
            {
                bool showAsFile = IsStackFile(path, isFile);
                string name = StackItemName(path, showAsFile);
                var vm = new StackItemVm(
                    path,
                    name.Length > 0 ? name : path,
                    showAsFile,
                    (item, delta) => MoveStackItem(item, delta, isFile),
                    item => RemoveStackItem(item, isFile));
                vms.Add(vm);
                if (showAsFile)
                    _ = LoadStackVmIconAsync(vm);
            }
        }
        RefreshStackList(isFile);
    }

    private void RefreshStackList(bool isFile)
    {
        var group = StackGroup(isFile);
        if (group == null) return;
        var vms = StackVms(isFile);
        for (int i = 0; i < vms.Count; i++)
            vms[i].SetPosition(i, vms.Count);
        bool empty = vms.Count == 0;
        group.EmptyPanel.Visibility = empty ? Visibility.Visible : Visibility.Collapsed;
        group.ItemsList.Visibility = empty ? Visibility.Collapsed : Visibility.Visible;
        group.CountText.Text = Loc.F("{0} of 32", vms.Count);
    }

    private void SyncStackList(bool isFile)
    {
        var items = StackItems(isFile);
        items.Clear();
        foreach (var vm in StackVms(isFile))
            items.Add(vm.FullPath);
        RefreshStackList(isFile);
        Changed();
    }

    private void MoveStackItem(StackItemVm vm, int delta, bool isFile)
    {
        var vms = StackVms(isFile);
        int index = vms.IndexOf(vm), to = index + delta;
        if (index < 0 || to < 0 || to >= vms.Count) return;
        vms.Move(index, to);
        SyncStackList(isFile);
        var group = StackGroup(isFile);
        if (group != null)
            FocusRowButton(group.ItemsList, vm, delta < 0 ? "up" : "down");
    }

    private void RemoveStackItem(StackItemVm vm, bool isFile)
    {
        var vms = StackVms(isFile);
        int index = vms.IndexOf(vm);
        if (index < 0) return;
        vms.RemoveAt(index);
        SyncStackList(isFile);
        var group = StackGroup(isFile);
        if (group != null && vms.Count > 0)
            FocusRowButton(group.ItemsList, vms[Math.Min(index, vms.Count - 1)], "remove");
    }

    private void OnStackDragCompleted(bool isFile)
    {
        var vms = StackVms(isFile);
        var items = StackItems(isFile);
        if (vms.Select(v => v.FullPath).SequenceEqual(items)) return;
        SyncStackList(isFile);
    }

    private async Task LoadStackVmIconAsync(StackItemVm vm)
    {
        if (vm.FullPath.Length == 0) return;
        if (!_stackIconCache.TryGetValue(vm.FullPath, out var source))
        {
            var img = await ShellIcons.LoadAsync(vm.FullPath, 96);
            if (_session.Closed ||
                (!StackVms(isFile: true).Contains(vm) && !StackVms(isFile: false).Contains(vm)))
            {
                return;
            }
            if (img != null)
            {
                var bmp = new WriteableBitmap(img.Width, img.Height);
                using (var stream = bmp.PixelBuffer.AsStream()) stream.Write(img.Bgra, 0, img.Bgra.Length);
                bmp.Invalidate();
                source = bmp;
                _stackIconCache[vm.FullPath] = source;
            }
        }
        if (source != null) vm.Icon = source;
    }

    internal static bool IsStackFile(string path, bool defaultIsFile)
    {
        if (File.Exists(path)) return true;
        if (Directory.Exists(path)) return false;
        return defaultIsFile;
    }

    internal static string StackItemName(string path, bool isFile)
    {
        if (isFile)
        {
            string stem = Path.GetFileNameWithoutExtension(path);
            if (stem.Length > 0) return stem;
            string file = Path.GetFileName(path);
            return file.Length > 0 ? file : path;
        }
        string trimmed = path.TrimEnd('\\', '/');
        string name = Path.GetFileName(trimmed);
        return name.Length > 0 ? name : (trimmed.Length > 0 ? trimmed : path);
    }

    internal void SetStackItemIcon(string path, bool isFile, Image picture, IconView glyph)
    {
        glyph.Icon = isFile ? Icon.File : Icon.Folder;
        if (!isFile || path.Length == 0)
        {
            picture.Tag = null;
            picture.Visibility = Visibility.Collapsed;
            glyph.Visibility = Visibility.Visible;
            return;
        }
        picture.Tag = path;
        if (_stackIconCache.TryGetValue(path, out var cached))
        {
            picture.Source = cached;
            picture.Visibility = Visibility.Visible;
            glyph.Visibility = Visibility.Collapsed;
            return;
        }
        picture.Visibility = Visibility.Collapsed;
        glyph.Visibility = Visibility.Visible;
        _ = LoadStackFileIconAsync(path, picture, glyph);
    }

    private async Task LoadStackFileIconAsync(string path, Image picture, IconView glyph)
    {
        if (!_stackIconCache.TryGetValue(path, out var source))
        {
            var img = await ShellIcons.LoadAsync(path, 96);
            if (_session.Closed) return;
            if (img != null)
            {
                var bmp = new WriteableBitmap(img.Width, img.Height);
                using (var stream = bmp.PixelBuffer.AsStream()) stream.Write(img.Bgra, 0, img.Bgra.Length);
                bmp.Invalidate();
                source = bmp;
                _stackIconCache[path] = source;
            }
        }
        if (source != null && picture.Tag as string == path)
        {
            picture.Source = source;
            picture.Visibility = Visibility.Visible;
            glyph.Visibility = Visibility.Collapsed;
        }
    }

    private static string NormalizeStackPath(string path, bool isFile)
    {
        string trimmed = path.Trim();
        if (trimmed.Length == 0 || isFile) return trimmed;
        string? root = Path.GetPathRoot(trimmed);
        if (root != null)
        {
            while (trimmed.Length > root.Length && (trimmed[^1] == '\\' || trimmed[^1] == '/'))
                trimmed = trimmed[..^1];
        }
        return trimmed;
    }

    private void AddStackPaths(IEnumerable<string> paths, bool isFile)
    {
        var items = StackItems(isFile);
        bool added = false;
        foreach (string raw in paths)
        {
            string normalized = NormalizeStackPath(raw, isFile);
            if (normalized.Length == 0 || !Path.IsPathFullyQualified(normalized)) continue;
            bool known = items.Any(f => string.Equals(NormalizeStackPath(f, isFile), normalized, StringComparison.OrdinalIgnoreCase));
            if (items.Count >= 32 || known) continue;
            items.Add(normalized);
            added = true;
        }
        if (!added) return;
        if (!CurrentSettings.ShowFolderStacks)
        {
            CurrentSettings.ShowFolderStacks = true; // an entry added is a stack wanted
            LoadExtras();
        }
        FillStackList(isFile);
        Changed();
    }

    private Task PickStackAsync(bool isFile)
    {
        nint hwnd = WinRT.Interop.WindowNative.GetWindowHandle(this);
        if (isFile)
        {
            string[] picked = NativeFileDialog.PickFiles(hwnd, Loc.T("Files"), App.LogCrash);
            if (picked.Length > 0 && !_session.Closed)
                AddStackPaths(picked, isFile: true);
        }
        else
        {
            string? folder = NativeFileDialog.PickFolder(hwnd, App.LogCrash);
            if (folder != null && !_session.Closed)
                AddStackPaths([folder], isFile: false);
        }
        return Task.CompletedTask;
    }
}
