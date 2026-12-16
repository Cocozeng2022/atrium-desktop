using System.Diagnostics;
using System.Numerics;
using Microsoft.UI;
using Microsoft.UI.Composition;
using Microsoft.UI.Composition.SystemBackdrops;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Hosting;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using Windows.Foundation;
using Windows.UI;
using Windows.UI.ViewManagement;

namespace Atrium.Settings;

public sealed partial class MainWindow : Window, IDisposable
{
    // One slider tile: its group, UI range, and the mapping between the stored
    // value and the slider value (percentages are stored as 0..1).
    private sealed record SliderDef(string Group, string Title, double Min, double Max, double Step, string Unit,
        Func<BarSettings, double> Get, Action<BarSettings, double> Set, bool Material);

    private static SliderDef[] Sliders =>
    [
        new("clarity", Loc.T("Transparency"), 0, 100, 1, "%",
            s => s.Transparency * 100, (s, v) => s.Transparency = v / 100, true),
        new("clarity", Loc.T("Blur"), 0, 100, 1, "%",
            s => s.Blur * 100, (s, v) => s.Blur = v / 100, true),
        new("edge", Loc.T("Refraction"), 0, 60, 1, "px",
            s => s.Refraction, (s, v) => s.Refraction = v, true),
        new("edge", Loc.T("Refraction edge"), 1, 80, 1, "px",
            s => s.Edge, (s, v) => s.Edge = v, true),
        new("edge", Loc.T("Dispersion"), 0, 50, 1, "%",
            s => s.Dispersion * 100, (s, v) => s.Dispersion = v / 100, true),
        new("light", Loc.T("Highlight"), 0, 100, 1, "%",
            s => s.Highlight * 100, (s, v) => s.Highlight = v / 100, true),
        new("light", Loc.T("Shadow"), 0, 100, 1, "%",
            s => s.Shadow * 100, (s, v) => s.Shadow = v / 100, true),

        new("size", Loc.T("Height"), 32, 120, 1, "px",
            s => s.Height, (s, v) => s.Height = v, false),
        new("size", Loc.T("Corner radius"), 0, 80, 1, "px",
            s => s.CornerRadius, (s, v) => s.CornerRadius = v, false),
        new("dock", Loc.T("Icon size"), 16, 64, 1, "px",
            s => s.IconSize, (s, v) => s.IconSize = v, false),
        new("dock", Loc.T("Icon spacing"), 2, 40, 1, "px",
            s => s.IconSpacing, (s, v) => s.IconSpacing = v, false),
        new("width", Loc.T("Fixed width"), 300, 4000, 10, "px",
            s => s.Width, (s, v) => s.Width = v, false),
        new("dock", Loc.T("Edge spacing"), 0, 200, 1, "px",
            s => s.Margin, (s, v) => s.Margin = v, false),
        new("dock", Loc.T("Hover magnification"), 100, 200, 5, "%",
            s => s.Magnify * 100, (s, v) => s.Magnify = v / 100, false),

        // The band above the bar that answers the pointer ahead of time (riseNear, magnifyNear).
        new("near", Loc.T("Enter distance"), 2, 160, 2, "px",
            s => s.NearEnter, (s, v) => s.NearEnter = v, false),
        new("near", Loc.T("Leave distance"), 2, 200, 2, "px",
            s => s.NearLeave, (s, v) => s.NearLeave = v, false),
        new("appVolume", Loc.T("Volume change per notch"), 1, 20, 1, "%",
            s => s.TaskbarAppVolumeStep, (s, v) => s.TaskbarAppVolumeStep = v, false),
    ];

    private static string[] PageTitles =>
    [
        Loc.T("Material"), Loc.T("Shape"), Loc.T("Taskbar"), Loc.T("Notifications"), Loc.T("Widgets"),
        Loc.T("Stage Manager"), Loc.T("Displays"), Loc.T("System"), Loc.T("Design language"), Loc.T("About"),
        Loc.T("Start menu"), Loc.T("Tray"), Loc.T("Status bar"), Loc.T("Time"), Loc.T("Input method"), Loc.T("Now Playing"), Loc.T("File Stacks"),
        Loc.T("Launchpad"), Loc.T("Menu bar"), Loc.T("Spotlight"),
    ];

    private readonly CoreClient _client = new();
    private readonly SettingsSession _session = new();
    private readonly List<(SliderDef Def, SliderTile Tile)> _rows = [];
    private SliderTile? _widthTile;
    private readonly List<(uint Rgb, Button Button, FrameworkElement Ring)> _tintButtons = [];
    private bool _loading;
    private bool _previewBusy, _previewPending;
    private Task<bool>? _saveTask;
    private bool _closePending, _closeAfterCore;
    private ContentDialog? _dialog; // the one shown (AskAsync)
    private readonly FrameworkElement[] _mains = [];
    private readonly FrameworkElement?[] _sides = [];
    private int _page;
    private bool _windowLoaded;
    private bool _folded; // a narrow window: the inspector's groups under the workspace
    private int _flashId;
    private bool _updatingCoreSwitch, _coreChanging = true;
    private Process? _coreProcess;
    private CancellationTokenSource? _updateCheck;

    public MainWindow(int startPage = -1)
    {
        InitializeComponent();
        SettingsSearch.PlaceholderText = Loc.T("Search settings");
        AutomationProperties.SetName(SettingsSearch, Loc.T("Search settings"));
        InitSidebarFade();
        InitMenuBarPage();
        AutomationProperties.SetAutomationId(SaveButton, "SaveButton");
        AutomationProperties.SetAutomationId(ClockSecondsSwitch.Switch, "ClockSecondsSwitch");
        // Windows 10 (#106): no Mica there, and a bitmap decoded during the first frame takes its XAML
        // renderer down; the logos come once the window is up.
        if (MicaController.IsSupported()) SystemBackdrop = new MicaBackdrop { Kind = MicaKind.Base };
        RootGrid.Loaded += (_, _) => DispatcherQueue.TryEnqueue(DispatcherQueuePriority.Low, () =>
        {
            var logo = new BitmapImage(new Uri("ms-appx:///Assets/atrium-256.png"));
            TitleLogo.Source = MainAbout.LogoImage.Source = logo;
        });
        BindPages();
        Title = App.WindowTitle;
        RootGrid.Language = Loc.Tag;
        Loc.Localize(RootGrid);
        // The inspector lives in its own ScrollViewer; localize it directly as
        // well, and again when a page (re)appears below.
        Loc.Localize(InspectorStack);
        Loc.Localize(FoldedInspector);
        LocalizeNav();
        RootGrid.Loaded += (_, _) =>
        {
            Loc.Localize(RootGrid);
            Loc.Localize(InspectorStack);
            ContinuousCorners.Install(RootGrid);
            LoadStageArt(); // the Stage Manager page's pictures, ready before it opens
#if ATRIUM_DEVELOPMENT
            ExportStageArtIfAsked();
#endif
            if (!_windowLoaded) { _windowLoaded = true; ActivateCurrentPageAfterLoad(); }
        };
        ExtendsContentIntoTitleBar = true;
        if (AppWindowTitleBar.IsCustomizationSupported())
            AppWindow.TitleBar.PreferredHeightOption = TitleBarHeightOption.Tall;
        SetTitleBar(AppTitleBar);
        InitTheme();
        AppWindow.SetIcon(Path.Combine(AppContext.BaseDirectory, "Assets", "atrium.ico"));
        nint hwnd = WinRT.Interop.WindowNative.GetWindowHandle(this);
        SetProp(hwnd, App.WindowProp, 1);
        uint dpi = GetDpiForWindow(hwnd);
        double scale = (dpi > 0 ? dpi : 96) / 96.0;
        // A roomy default (the preview is the centre of the window), never larger than the screen.
        if (DisplayArea.GetFromWindowId(AppWindow.Id, DisplayAreaFallback.Primary) is { } area)
        {
            var work = area.WorkArea;
            int width = Math.Min((int)(1440 * scale), work.Width * 92 / 100), height = Math.Min((int)(920 * scale), work.Height * 92 / 100);
            AppWindow.MoveAndResize(new Windows.Graphics.RectInt32(work.X + (work.Width - width) / 2, work.Y + (work.Height - height) / 2, width, height));
        }
        UpdateWindowMinimumSize();
        AppWindow.Closing += OnClosing;
        AppWindow.Changed += OnAppWindowChanged;
        VisibilityChanged += OnWindowVisibilityChanged;
        _updateMessage = (handle, message, wparam, lparam, id, data) =>
        {
            if (message == App.OpenPageMessage) { if (wparam.ToUInt64() < (ulong)_mains.Length) SelectPage((int)wparam.ToUInt64()); return IntPtr.Zero; }
            if (message == App.CloseForUninstallMessage) { _client.Dispose(); Close(); return IntPtr.Zero; }
            if (message == 0x02E0) UpdateWindowMinimumSize((uint)(wparam.ToUInt64() & 0xFFFF), lparam);
            if (message is 0x007E or 0x02E0 || (message == 0x001A && wparam.ToUInt64() == 0x002F))
            {
                DispatcherQueue.TryEnqueue(() =>
                {
                    if (_session.Closed) return;
                    RefreshDisplays();
                    UpdateWindowMinimumSize();
                }); // hotplug, DPI or work-area changed
            }

            return DefSubclassProc(handle, message, wparam, lparam);
        };
        SetWindowSubclass(hwnd, _updateMessage, 1, UIntPtr.Zero);
        Closed += (_, _) =>
        {
            TintButton.Flyout?.Hide();
            Dispose();
            RemoveProp(hwnd, App.WindowProp);
            RemoveWindowSubclass(hwnd, _updateMessage, 1);
            UnsubscribeTheme();
            UnsubscribeHero();
            _updateCheck?.Cancel();
            _session.Close();
            _downloadTimer?.Stop();
            _reconnectTimer?.Stop();
            StopDesignAnimations();
            _renderWorker?.Stop();
            _swatchWorker?.Stop();
            _fixedSwatchWorker?.Stop();
            _photoThawTimer?.Stop();
            ++_photoSelection;
            StopTiles();
            StopModules();
        };

        _mains =
        [
            MainMaterial, MainShape, MainDock, MainNotify, MainWidgets, MainStage, MainDisplays, MainSystem, DesignStack, MainAbout,
            MainStart, MainTray, MainStatus, MainClock, MainIme, ExtrasPage(NowPlayingPage), ExtrasPage(StacksPage), ExtrasPage(LaunchpadPage), MainMenuBar,
            ExtrasPage(SpotlightPage),
        ];
        _sides =
        [
            SideMaterial, SideShape, SideDock, SideNotify, SideWidgets, SideStage, null, null, null, null,
            SideStart, SideTray, SideStatus, SideClock, SideIme, ExtrasSide(NowPlayingPage), ExtrasSide(StacksPage), ExtrasSide(LaunchpadPage), SideMenuBar,
            ExtrasSide(SpotlightPage),
        ];
        InitDisplays();
        InitUpdates();
        LoupeSwitch.IsOn = true;
        BuildRows();
        BuildTintSwatches();
        InitPins();
        InitSources();
        InitHero();
        PhotoChanged += () =>
        {
            if (!_windowLoaded) return;
            if (WidgetMapShown) ShowWidgetMap();
            if (_page == 4) RefreshGallery();
            if (_page == 3) ShowNotifyPreview(false);
            if (_page == 5) ShowStagePreview(false);
            if (_page >= 10) ShowModulePreview(_page);
            if (MaterialScenePage >= 0) ShowModulePreview(MaterialScenePage);
        };
        MainAbout.PathLabel.Text = CoreClient.SettingsPath;
        var v = typeof(MainWindow).Assembly.GetName().Version;
        MainAbout.VersionLabel.Text = Loc.F("Version {0}", v?.ToString(3) ?? "1.0.0");
        ShowStatus(false);
        // `--page widgets` (the widgets' menu): open on that page.
        int page = startPage >= 0 ? startPage : App.PageFromArgs(Environment.GetCommandLineArgs()) ?? 0;
        SelectPage(page);
        _ = ConnectAndLoadAsync();
    }

    private void BindPages()
    {
        MainSystem.Bind(() => CurrentSettings, () => _loading, Changed);
        SideStart.Bind(() => CurrentSettings, () => _loading, Changed);
        SideStage.Bind(() => CurrentSettings, () => _loading, refreshPreview =>
        {
            Changed();
            if (refreshPreview && _page == 5) ShowStagePreview(true);
        });
        SideWidgets.Bind(
            () => CurrentSettings,
            () => _loading,
            () => { UpdateGallery(); if (!_loading) Changed(); },
            () =>
            {
                ShowWidgetMap();
                Changed();
            },
            () => { Changed(); if (WidgetMapShown) ShowWidgetMap(); if (_page == 4) RefreshGallery(); },
            () => { Changed(); if (WidgetMapShown) ShowWidgetMap(); if (_page == 4) RefreshGallery(); },
            Changed);
    }

    // A language switch builds the new settings window while this one is
    // still open; release the core pipe first so the new window can connect.
    internal void ReleaseForReload()
    {
        TintButton.Flyout?.Hide();
        RemoveProp(WinRT.Interop.WindowNative.GetWindowHandle(this), App.WindowProp);
        UnsubscribeTheme();
        UnsubscribeHero();
        _session.Close();
        _updateCheck?.Cancel();
        _downloadTimer?.Stop();
        _reconnectTimer?.Stop();
        _settingsWatcher?.Dispose();
        _settingsWatcher = null;
        _widgetWatcher?.Dispose();
        _widgetWatcher = null;
        _client.Dispose();
    }

    public void Dispose()
    {
        _client.Dispose();
        _coreProcess?.Dispose();
        _widgetWatcher?.Dispose();
        _settingsWatcher?.Dispose();
    }

    // ---- Rows ----

    // Every slider is a tile in its group's grid: after the group's other tiles, or before them
    // where the sliders lead (the tint, the notification switch).
    private void BuildRows()
    {
        // The basic three are tiles in the workspace; the rest are plain rows in the inspector.
        var groups = new Dictionary<string, (Panel Panel, bool First, bool Flat)>
        {
            ["clarity"] = (ClarityTiles, true, false),
            ["edge"] = (EdgeRows, false, true),
            ["light"] = (LightRows, false, true),
            ["size"] = (SizeRows, false, true),
            ["width"] = (WidthRows, false, true),
            ["dock"] = (DockRows, false, true),
            ["notify"] = (NotifyRows, true, true),
            ["near"] = (NearRows, false, true),
            ["appVolume"] = (TaskbarAppVolumeRows, false, true),
        };
        var placed = new Dictionary<string, int>();
        foreach (var d in Sliders)
        {
            var (panel, first, flat) = groups[d.Group];
            var tile = new SliderTile { Flat = flat };
            tile.Configure(d.Title, d.Min, d.Max, d.Step, d.Unit);
            tile.UserValueChanged += v => OnSliderChanged(d, v);
            tile.Engaged += on => OnEngage(d.Title, on);
            _rows.Add((d, tile));
            if (d.Group == "width") _widthTile = tile;
            int at = first ? placed.GetValueOrDefault(d.Group) : panel.Children.Count;
            panel.Children.Insert(at, tile);
            placed[d.Group] = at + 1;
        }
        UpdateWidthSliderRange();
        AutoWidthSwitch.GotFocus += (_, _) => OnEngage(Loc.T("Fixed width"), true);
        AutoWidthSwitch.LostFocus += (_, _) => OnEngage(Loc.T("Fixed width"), false);
    }

    private static readonly (string Name, uint Rgb)[] TintChoices =
    [
        ("White", 0xFFFFFF), ("Warm white", 0xFFE6C8), ("Cool blue", 0xD3E6FF), ("Rose", 0xFFD0DC), ("Mint", 0xCCF4E0), ("Graphite", 0x2E3138),
    ];

    private void BuildTintSwatches()
    {
        const double Size = Design.ControlSwatchSize, Ring = Design.ControlSwatchRing;
        var style = (Style)Application.Current.Resources["SwatchButtonStyle"];
        foreach (var (name, rgb) in TintChoices)
        {
            var ring = new Microsoft.UI.Xaml.Shapes.Ellipse
            {
                Width = Ring,
                Height = Ring,
                Stroke = Tokens.Brush("AccentBrush"),
                StrokeThickness = Design.ControlSwatchRingStroke,
                Opacity = 0,
                OpacityTransition = new ScalarTransition { Duration = TimeSpan.FromMilliseconds(160) }
            };
            var dot = new Microsoft.UI.Xaml.Shapes.Ellipse
            {
                Width = Size,
                Height = Size,
                Fill = new SolidColorBrush(TintColor(rgb)),
                Stroke = Tokens.Brush("CardStrokeBrush"),
                StrokeThickness = 1,
            };
            var button = new Button
            {
                Content = new Grid { Width = Ring, Height = Ring, Children = { dot, ring } },
                Style = style,
            };
            AutomationProperties.SetName(button, Loc.F("Tint {0}", Loc.T(name)));
            ToolTipService.SetToolTip(button, Loc.T(name));
            uint captured = rgb;
            button.Click += (_, _) => SetTint(captured);
            _tintButtons.Add((rgb, button, ring));
            TintSwatches.Children.Add(button);
        }
    }

    private void SetTint(uint rgb)
    {
        EditMaterial(s => s.Tint = rgb);
        MarkCustom();
        _loading = true;
        TintPicker.Color = TintColor(rgb);
        _loading = false;
        ShowTint();
        Changed();
    }

    private void ShowTint()
    {
        uint tint = MaterialView.Tint;
        bool isPreset = false;
        foreach (var (rgb, _, ring) in _tintButtons)
        {
            bool match = rgb == tint;
            ring.Opacity = match ? 1 : 0;
            isPreset |= match;
        }
        TintSwatch.Fill = isPreset ? Tokens.Brush("FillBrush") : new SolidColorBrush(TintColor(tint));
        TintPlusIcon.Visibility = isPreset ? Visibility.Visible : Visibility.Collapsed;
        TintCustomRing.Opacity = isPreset ? 0 : 1;
        TintHex.Text = "#" + tint.ToString("X6", System.Globalization.CultureInfo.InvariantCulture);
    }

    // ---- Controls <-> settings ----

    private void LoadIntoControls()
    {
        _loading = true;
        foreach (var (d, card) in _rows)
            if (!d.Material) card.SetValue(d.Get(CurrentSettings));
        LoadMaterialControls(); // the material: the global one's or the chosen surface's
        (Photo.Selected switch
        { "wallpaper" => BgWallpaper, "paper" => BgPaper, "geometry" => BgGeometry, "layers" => BgLayers, _ => BgSpecimen }).IsChecked = true;
        ClockSwitch.IsOn = CurrentSettings.ShowClock;
        ClockSecondsSwitch.IsOn = CurrentSettings.ShowClockSeconds;
        UpdateClockOptions();
        TraySwitch.IsOn = CurrentSettings.ShowTray;
        TrayHostSwitch.IsOn = CurrentSettings.TrayHost;
        SideStart.Load(CurrentSettings);
        StatusSwitch.IsOn = CurrentSettings.ShowStatus;
        NotificationsSwitch.IsOn = CurrentSettings.ShowNotifications;
        DesktopSwitch.IsOn = CurrentSettings.ShowDesktop;
        AttentionLightSwitch.IsOn = CurrentSettings.AttentionLight;
        AttentionBounceSwitch.IsOn = CurrentSettings.AttentionBounce;
        MoonriseSwitch.IsOn = CurrentSettings.Moonrise;
        MoonriseGameHideSwitch.IsOn = CurrentSettings.MoonriseGameHide;
        MoonClickThroughSwitch.IsOn = CurrentSettings.MoonClickThrough;
        MoonNoAutoFallSwitch.IsOn = CurrentSettings.MoonNoAutoFall;
        (CurrentSettings.MoonQuality switch
        {
            "best" => MoonQualityBest,
            "none" => MoonQualityNone,
            _ => MoonQualityBalanced,
        }).IsChecked = true;
        (CurrentSettings.MoonEdge == "bottom" ? MoonEdgeBottom : MoonEdgeDock).IsChecked = true;
        BarBadgesSwitch.IsOn = CurrentSettings.BarBadges;
        AutoWidthSwitch.IsOn = CurrentSettings.AutoWidth;
        UpdateWidthSliderRange();
        HoverRiseSwitch.IsOn = CurrentSettings.HoverRise;
        RiseNearSwitch.IsOn = CurrentSettings.RiseNear;
        MagnifyNearSwitch.IsOn = CurrentSettings.MagnifyNear;
        UpdateRiseNearDependent();
        RunningSwitch.IsOn = CurrentSettings.ShowRunning;
        ClickWindowPickerSwitch.IsOn = CurrentSettings.ClickWindowPicker;
        TouchGesturesSwitch.IsOn = CurrentSettings.TouchGestures;
        TaskbarAppVolumeSwitch.IsOn = CurrentSettings.TaskbarAppVolume;
        TaskbarAppVolumeOptions.Visibility = CurrentSettings.TaskbarAppVolume ? Visibility.Visible : Visibility.Collapsed;
        GenieSwitch.IsOn = CurrentSettings.GenieMinimize;
        WindowGlassSwitch.IsOn = CurrentSettings.WindowGlass;
        PopupGlassSwitch.IsOn = CurrentSettings.PopupGlass;
        LoadMenuBarPage();
        GenieSpeedRow.Visibility = CurrentSettings.GenieMinimize ? Visibility.Visible : Visibility.Collapsed;
        (CurrentSettings.GenieSpeed switch
        { "fastest" => GenieSpeedFastest, "fast" => GenieSpeedFast, "slow" => GenieSpeedSlow, _ => GenieSpeedNormal }).IsChecked = true;
        NotifyShowIconSwitch.IsOn = CurrentSettings.NotifyShowIcon;
        HideBodySwitch.IsOn = CurrentSettings.NotifyHideBody;
        NotifyFullscreenSwitch.IsOn = CurrentSettings.NotifyFullscreen;
        ImeStatusSwitch.IsOn = CurrentSettings.ImeStatus;
        ImeBubbleSwitch.IsOn = CurrentSettings.ImeBubble;
        ImeBubbleSwitch.IsEnabled = CurrentSettings.ImeStatus;
        bool notifyCorner = BarSettings.NotifyCorners.Contains(CurrentSettings.NotifyPlacement);
        if (notifyCorner) _notifyCorner = CurrentSettings.NotifyPlacement;
        (notifyCorner ? NotifyAtCorner : NotifyAtDock).IsChecked = true;
        NotifyCornerRow.Visibility = notifyCorner ? Visibility.Visible : Visibility.Collapsed;
        (_notifyCorner switch
        { "topLeft" => NotifyTopLeft, "bottomLeft" => NotifyBottomLeft, "bottomRight" => NotifyBottomRight, _ => NotifyTopRight }).IsChecked = true;
        RefreshSources();
        if (ModuleGallery.Children.Count > 0) RefreshModuleGallery(); // also when the page already shows (opened on it, before the settings came)
        LoadExtras();
        BarSwitch.IsOn = CurrentSettings.Bar;
        UpdateBarModule();
        SideWidgets.Load(CurrentSettings);
        SideStage.Load(CurrentSettings);
        RebuildExcluded();
        MainSystem.Load(CurrentSettings);
        MainAbout.Load(CurrentSettings);
        (CurrentSettings.StatusStyle == "icons" ? StatusIcons : StatusRing).IsChecked = true;
        (CurrentSettings.ControlButtonSize <= 56 ? ButtonSmall : CurrentSettings.ControlButtonSize >= 72 ? ButtonLarge : ButtonMedium).IsChecked = true;
        (CurrentSettings.AutoHide switch { "never" => HideNever, "always" => HideAlways, _ => HideFullscreen }).IsChecked = true;
        BarDodgeSwitch.IsOn = CurrentSettings.BarDodge;
        BarDodgeSwitch.Visibility = CurrentSettings.AutoHide != "always" ? Visibility.Visible : Visibility.Collapsed;
        BarReserveSwitch.IsOn = CurrentSettings.BarReserve;
        BarFullscreenHideSwitch.IsOn = CurrentSettings.BarFullscreenHide;
        DesktopIconsAvoidSwitch.IsOn = CurrentSettings.DesktopIconsAvoid;
        VisibleOptions.Visibility = CurrentSettings.AutoHide == "never" ? Visibility.Visible : Visibility.Collapsed;
        (CurrentSettings.BarEdge switch { "top" => EdgeTop, "left" => EdgeLeft, "right" => EdgeRight, _ => EdgeBottom }).IsChecked = true;
        LoadDisplayControls();
        (CurrentSettings.TextColor switch { "light" => TextLight, "dark" => TextDark, _ => TextAuto }).IsChecked = true;
        UpdateGallery();
        RebuildPins();
        MainDock.ContextMenuSwitch.IsOn = CurrentSettings.WindowsContextMenu;
        _loading = false;
        RefreshLoadedPreviews(true);
    }

    private static Color TintColor(uint rgb) => Color.FromArgb(255, (byte)(rgb >> 16), (byte)(rgb >> 8), (byte)rgb);

    private void Set(Action<BarSettings> apply)
    {
        if (_loading) return;
        apply(CurrentSettings);
        Changed();
    }

    private void OnSliderChanged(SliderDef d, double v)
    {
        if (_loading) return;
        if (d.Material) EditMaterial(s => d.Set(s, v));
        else d.Set(CurrentSettings, v);
        if (d.Group == "width" && CurrentSettings.AutoWidth)
        {
            CurrentSettings.AutoWidth = false;
            bool was = _loading;
            _loading = true;
            AutoWidthSwitch.IsOn = false;
            _loading = was;
        }
        if (d.Material) MarkCustom();
        Changed();
    }

    private void MarkCustom()
    {
        EditMaterial(s => s.Preset = "custom");
        bool was = _loading;
        _loading = true;
        PresetCustom.IsChecked = true;
        _loading = was;
    }

    private void OnPresetChecked(object sender, RoutedEventArgs e)
    {
        if (_loading || sender is not RadioButton { Tag: string tag }) return;
        EditMaterial(s =>
        {
            if (tag == "liquid") s.ApplyMaterial(BarSettings.Liquid());
            else if (tag == "frosted") s.ApplyMaterial(BarSettings.Frosted());
            else s.Preset = "custom";
        });
        LoadIntoControls();
        Changed();
    }

    private void OnTintChanged(ColorPicker sender, ColorChangedEventArgs args)
    {
        if (_loading) return;
        uint tint = ((uint)args.NewColor.R << 16) | ((uint)args.NewColor.G << 8) | args.NewColor.B;
        EditMaterial(s => s.Tint = tint);
        MarkCustom();
        ShowTint();
        Changed();
    }

    private void OnClockToggled(object sender, RoutedEventArgs e)
    {
        if (_loading) return;
        CurrentSettings.ShowClock = ClockSwitch.IsOn;
        UpdateClockOptions();
        Changed();
    }

    // Seconds only matter while the clock itself is shown.
    private void UpdateClockOptions()
    {
        ClockSecondsSwitch.IsEnabled = CurrentSettings.ShowClock;
        ClockSecondsSwitch.Opacity = CurrentSettings.ShowClock ? 1 : Design.ControlDisabledContent;
    }

    private void OnBarContentToggled(object sender, RoutedEventArgs e) => Set(s =>
    {
        s.ShowTray = TraySwitch.IsOn;
        s.TrayHost = TrayHostSwitch.IsOn;
        MainSystem.RefreshRemoteNote(s.TrayHost);
        s.ShowStatus = StatusSwitch.IsOn;
        s.ShowNotifications = NotificationsSwitch.IsOn;
        s.ShowDesktop = DesktopSwitch.IsOn;
        s.AttentionLight = AttentionLightSwitch.IsOn;
        s.AttentionBounce = AttentionBounceSwitch.IsOn;
        s.BarBadges = BarBadgesSwitch.IsOn;
    });

    private void OnMoonriseToggled(object sender, RoutedEventArgs e) => Set(s => s.Moonrise = MoonriseSwitch.IsOn);
    private void OnMoonriseGameHideToggled(object sender, RoutedEventArgs e)
    {
        if (_loading) return;
        Set(s => s.MoonriseGameHide = MoonriseGameHideSwitch.IsOn);
    }
    private void OnMoonNoAutoFallToggled(object sender, RoutedEventArgs e) => Set(s => s.MoonNoAutoFall = MoonNoAutoFallSwitch.IsOn);
    private void OnMoonClickThroughToggled(object sender, RoutedEventArgs e) => Set(s => s.MoonClickThrough = MoonClickThroughSwitch.IsOn);
    private void OnMoonQualityChecked(object sender, RoutedEventArgs e)
    {
        if (_loading) return;
        string tag = (sender as FrameworkElement)?.Tag as string ?? "balanced";
        Set(s => s.MoonQuality = tag is "best" or "none" ? tag : "balanced");
    }
    private void OnMoonEdgeChecked(object sender, RoutedEventArgs e)
    {
        if (_loading) return;
        Set(s => s.MoonEdge = (sender as FrameworkElement)?.Tag as string == "bottom" ? "bottom" : "dock");
    }

    private void OnHoverRiseToggled(object sender, RoutedEventArgs e)
    {
        if (_loading) return;
        CurrentSettings.HoverRise = HoverRiseSwitch.IsOn;
        UpdateRiseNearDependent();
        Changed();
    }

    // The early rise only means something while the glass rises with the wave at all.
    private void UpdateRiseNearDependent()
    {
        RiseNearSwitch.Opacity = CurrentSettings.HoverRise ? 1 : Design.ControlDisabledContent;
        RiseNearSwitch.IsHitTestVisible = CurrentSettings.HoverRise;
    }

    private void OnImeStatusToggled(object sender, RoutedEventArgs e)
    {
        if (_loading) return;
        CurrentSettings.ImeStatus = ImeStatusSwitch.IsOn;
        ImeBubbleSwitch.IsEnabled = ImeStatusSwitch.IsOn; // the bubble announces what the status reads
        Changed();
    }

    // The bar module: off, its own options and the notification cards have nothing to act on.
    private void OnBarToggled(object sender, RoutedEventArgs e)
    {
        if (_loading) return;
        CurrentSettings.Bar = BarSwitch.IsOn;
        UpdateBarModule();
        Changed();
    }

    private void UpdateBarModule()
    {
        foreach (var part in new FrameworkElement[] { DockContent, DockLayout, SideNotify })
        {
            part.Opacity = CurrentSettings.Bar ? 1 : Design.ControlDisabledContent;
            part.IsHitTestVisible = CurrentSettings.Bar;
        }
    }

    private void OnAutoHideChecked(object sender, RoutedEventArgs e)
    {
        if (_loading || sender is not RadioButton { Tag: string tag }) return;
        CurrentSettings.AutoHide = tag;
        BarDodgeSwitch.Visibility = tag != "always" ? Visibility.Visible : Visibility.Collapsed;
        VisibleOptions.Visibility = tag == "never" ? Visibility.Visible : Visibility.Collapsed;
        Changed();
    }

    private void UpdateWidthSliderRange()
    {
        if (_widthTile is null) return;
        double maxWidth = DesktopDisplay.ComputeDisplayWidthLimit(
            _displays, CurrentSettings.DockDisplayMode, CurrentSettings.DockDisplay, CurrentSettings.BarEdge);
        bool was = _loading;
        _loading = true;
        _widthTile.SetRange(300, maxWidth);
        _widthTile.SetValue(CurrentSettings.Width);
        _loading = was;
    }

    private void OnClockSecondsToggled(object s, RoutedEventArgs e) => Set(x => x.ShowClockSeconds = ClockSecondsSwitch.IsOn);
    private void OnAutoWidthToggled(object s, RoutedEventArgs e) => Set(x => x.AutoWidth = AutoWidthSwitch.IsOn);
    private void OnRiseNearToggled(object s, RoutedEventArgs e) => Set(x => x.RiseNear = RiseNearSwitch.IsOn);
    private void OnMagnifyNearToggled(object s, RoutedEventArgs e) => Set(x => x.MagnifyNear = MagnifyNearSwitch.IsOn);
    private void OnRunningToggled(object s, RoutedEventArgs e) => Set(x => x.ShowRunning = RunningSwitch.IsOn);
    private void OnTaskbarAppVolumeToggled(object s, RoutedEventArgs e) => Set(x =>
    {
        x.TaskbarAppVolume = TaskbarAppVolumeSwitch.IsOn;
        TaskbarAppVolumeOptions.Visibility = x.TaskbarAppVolume ? Visibility.Visible : Visibility.Collapsed;
    });
    private void OnClickWindowPickerToggled(object s, RoutedEventArgs e) => Set(x => x.ClickWindowPicker = ClickWindowPickerSwitch.IsOn);
    private void OnTouchGesturesToggled(object s, RoutedEventArgs e) => Set(x => x.TouchGestures = TouchGesturesSwitch.IsOn);
    private void OnGenieToggled(object s, RoutedEventArgs e) => Set(x =>
    {
        x.GenieMinimize = GenieSwitch.IsOn;
        GenieSpeedRow.Visibility = GenieSwitch.IsOn ? Visibility.Visible : Visibility.Collapsed;
    });
    private void OnGenieSpeedChecked(object s, RoutedEventArgs e) { if (s is RadioButton { Tag: string t }) Set(x => x.GenieSpeed = t); }
    private void OnWindowGlassToggled(object s, RoutedEventArgs e) => Set(x => x.WindowGlass = WindowGlassSwitch.IsOn);
    private void OnPopupGlassToggled(object s, RoutedEventArgs e) => Set(x => x.PopupGlass = PopupGlassSwitch.IsOn);
    private void OnImeBubbleToggled(object s, RoutedEventArgs e) => Set(x => x.ImeBubble = ImeBubbleSwitch.IsOn);
    private void OnBarDodgeToggled(object s, RoutedEventArgs e) => Set(x => x.BarDodge = BarDodgeSwitch.IsOn);
    private void OnBarReserveToggled(object s, RoutedEventArgs e) => Set(x => x.BarReserve = BarReserveSwitch.IsOn);
    private void OnBarFullscreenHideToggled(object s, RoutedEventArgs e) => Set(x => x.BarFullscreenHide = BarFullscreenHideSwitch.IsOn);
    private void OnDesktopIconsAvoidToggled(object s, RoutedEventArgs e) => Set(x => x.DesktopIconsAvoid = DesktopIconsAvoidSwitch.IsOn);
    private void OnStatusStyleChecked(object s, RoutedEventArgs e) { if (s is RadioButton { Tag: string t }) Set(x => x.StatusStyle = t); }
    private void OnButtonSizeChecked(object s, RoutedEventArgs e)
    {
        if (s is RadioButton { Tag: string t } && int.TryParse(t, out int size)) Set(x => x.ControlButtonSize = size);
    }
    private void OnBarEdgeChecked(object s, RoutedEventArgs e)
    {
        if (_loading || s is not RadioButton { Tag: string t }) return;
        CurrentSettings.BarEdge = t;
        UpdateWidthSliderRange();
        Changed();
    }
    private void OnTextColorChecked(object s, RoutedEventArgs e) { if (s is RadioButton { Tag: string t }) Set(x => x.TextColor = t); }

    private void Changed()
    {
        _session.MarkEdited();
        UpdateButtons();
        RefreshLoadedPreviews(false);
        SchedulePreview();
    }

    // Title-bar actions appear while there is something to save, and briefly after a save.
    private void UpdateButtons()
    {
        bool dirty = _session.Initialized && _session.HasUnsavedChanges;
        bool canEdit = dirty && _saveTask == null;
        RevertButton.IsEnabled = canEdit; SaveButton.IsEnabled = canEdit && !_session.HasPinOverflow;
        _flashId++;
        DirtyText.Text = Loc.T("Unsaved");
        DirtyDot.Fill = Tokens.Brush("OrangeBrush");
        RevertButton.Visibility = SaveButton.Visibility = Visibility.Visible;
        ShowSaveBar(dirty);
    }

    private void ShowSaveBar(bool on)
    {
        SaveBar.OpacityTransition ??= new ScalarTransition { Duration = TimeSpan.FromMilliseconds(160) };
        SaveBar.Opacity = on ? 1 : 0;
        SaveBar.IsHitTestVisible = on;
    }

    private async void FlashSaved()
    {
        int id = ++_flashId;
        DirtyText.Text = Loc.T("Saved");
        DirtyDot.Fill = Tokens.Brush("GreenBrush");
        RevertButton.Visibility = SaveButton.Visibility = Visibility.Collapsed;
        ShowSaveBar(true);
        await Task.Delay(1600);
        if (!_session.Closed && id == _flashId) ShowSaveBar(false);
    }

    // At most one preview in flight; the newest state is sent when it returns,
    // so dragging a slider never queues up stale frames.
    private async void SchedulePreview()
    {
        if (!_session.Initialized || !_client.Connected || _session.Closed || _session.HasPinOverflow) return;
        if (_previewBusy) { _previewPending = true; return; }
        _previewBusy = true;
        do
        {
            _previewPending = false;
            if (!_session.Initialized || _session.HasPinOverflow) break;
            await _client.PreviewAsync(CurrentSettings.Clone());
            await Task.Delay(16);
        } while (_previewPending && _session.Initialized && !_session.Closed && !_session.HasPinOverflow);
        _previewBusy = false;
        if (!_session.Closed && !_client.Connected) ShowStatus(false);
    }

    private async void OnSave(object sender, RoutedEventArgs e) { if (_session.Initialized && _saveTask == null) await SaveAsync(); }

    private async Task<bool> SaveAsync()
    {
        if (!_session.Initialized) return false;
        if (_saveTask != null)
        {
            if (!await _saveTask) return false;
            if (!_session.HasUnsavedChanges) return true;
        }
        var task = SaveCoreAsync();
        _saveTask = task;
        UpdateButtons();
        try { return await task; }
        finally
        {
            if (ReferenceEquals(_saveTask, task)) _saveTask = null;
            if (!_session.Closed)
            {
                RevertButton.IsEnabled = _session.Initialized && _session.HasUnsavedChanges;
                SaveButton.IsEnabled = _session.Initialized && _session.HasUnsavedChanges && !_session.HasPinOverflow;
            }
        }
    }

    private async Task<bool> SaveCoreAsync()
    {
        if (_session.HasPinOverflow) { ShowPinOverflow(); return false; }
        // What is saved is this snapshot: edits made while it is on its way stay unsaved.
        var sent = _session.Draft.Clone();
        bool languageChanged = sent.Language != _session.Saved.Language;
        var result = await _client.CommitAsync(sent.Clone(), _session.InstanceId, _session.Revision);
        if (_session.Closed) return false;
        if (result.IsConflict && result.ServerSaved != null)
        {
            _session.ApplyConflict(result.ServerSaved, result.Revision, result.InstanceId);
            LoadIntoControls();
            UpdateButtons();
            if (_session.HasPinOverflow) { ShowPinOverflow(); ShowStatus(_client.Connected); return false; }
            if (_session.HasUnsavedChanges)
            {
                SchedulePreview();
                ShowMessage(InfoBarSeverity.Warning, Loc.T("Settings changed elsewhere"),
                    Loc.T("The core settings changed before saving. Your unsubmitted edits were kept; review them and click Save again."));
                ShowStatus(_client.Connected);
                return false;
            }
        }
        else if (!result.Succeeded) { ShowMessage(InfoBarSeverity.Error, Loc.T("Could not save"), result.Error ?? Loc.T("Could not save")); return false; }
        else { _session.ApplyCommitSuccess(sent, result.InstanceId, result.Revision); }
        // The settings window's XAML is Chinese source text: re-create it in
        // the new language, carrying edits made while the save was in flight.
        if (languageChanged)
        {
            Loc.Apply(sent.Language);
            App.ReloadWindow(7, _session.Draft, _session.Saved);
            return true;
        }
        Status.IsOpen = false;
        UpdateButtons();
        if (result.Warning is { } warning)
            ShowMessage(InfoBarSeverity.Warning, Loc.T("Settings saved"), warning);
        else if (!_session.HasUnsavedChanges) FlashSaved(); // edits made meanwhile keep the capsule as it is
        ShowStatus(_client.Connected);
        return true;
    }

    private async void OnRevert(object sender, RoutedEventArgs e)
    {
        if (!_session.Initialized) return;
        _session.Revert(); Status.IsOpen = false;
        LoadIntoControls(); UpdateButtons();
        await _client.CancelAsync();
    }

    // A group's "restore defaults": its parameters (and what goes with them) back to the defaults.
    private void OnGroupReset(object sender, RoutedEventArgs e)
    {
        if (sender is not FrameworkElement { Tag: string group }) return;
        var d = BarSettings.Liquid();
        if (group is "clarity" or "edge" or "light")
        {
            // The page's material: the global one or the chosen surface's.
            EditMaterial(s =>
            {
                foreach (var (def, _) in _rows)
                    if (def.Group == group) def.Set(s, def.Get(d));
                if (group == "clarity") s.Tint = d.Tint;
                s.Preset = s.SameMaterial(BarSettings.Liquid()) ? "liquid" : s.SameMaterial(BarSettings.Frosted()) ? "frosted" : "custom";
            });
            LoadIntoControls();
            Changed();
            return;
        }
        foreach (var (def, _) in _rows)
            if (def.Group == group) def.Set(CurrentSettings, def.Get(d));
        if (group == "width") CurrentSettings.AutoWidth = d.AutoWidth;
        if (group == "size")
        {
            CurrentSettings.HoverRise = d.HoverRise;
            CurrentSettings.RiseNear = d.RiseNear;
            CurrentSettings.MagnifyNear = d.MagnifyNear;
        }
        if (group == "notify")
        {
            CurrentSettings.NotifyTimeout = d.NotifyTimeout;
            CurrentSettings.NotifyAlways = d.NotifyAlways;
            CurrentSettings.NotifyShowIcon = d.NotifyShowIcon;
            CurrentSettings.NotifyHideBody = d.NotifyHideBody;
            CurrentSettings.NotifyFullscreen = d.NotifyFullscreen;
            CurrentSettings.NotifyPlacement = d.NotifyPlacement;
            CurrentSettings.Moonrise = d.Moonrise;
            CurrentSettings.MoonriseGameHide = d.MoonriseGameHide;
            CurrentSettings.MoonClickThrough = d.MoonClickThrough;
            CurrentSettings.MoonNoAutoFall = d.MoonNoAutoFall;
            CurrentSettings.MoonQuality = d.MoonQuality;
            CurrentSettings.MoonEdge = d.MoonEdge;
        }
        LoadIntoControls();
        Changed();
    }

    // The material back to the Liquid preset (layout, apps and sources stay as they are).
    private void OnDefaults(object sender, RoutedEventArgs e)
    {
        EditMaterial(s => s.ApplyMaterial(BarSettings.Liquid()));
        LoadIntoControls();
        Changed();
    }

    // ---- Theme ----

    // Windows' colours: switched between light and dark while the window is open, the window follows.
    private readonly UISettings _colors = new();
    private TypedEventHandler<UISettings, object>? _colorsChanged;

    private void InitTheme()
    {
        _colorsChanged = (_, _) => DispatcherQueue.TryEnqueue(FollowSystemTheme);
        _colors.ColorValuesChanged += _colorsChanged;
        FollowSystemTheme();
    }

    private void UnsubscribeTheme()
    {
        if (_colorsChanged == null) return;
        _colors.ColorValuesChanged -= _colorsChanged;
        _colorsChanged = null;
    }

    private void FollowSystemTheme()
    {
        if (_session.Closed || App.ThemeOverride != null) return;
        var background = _colors.GetColorValue(UIColorType.Background);
        bool dark = background.R + background.G + background.B < 3 * 128;
        RootGrid.RequestedTheme = dark ? ElementTheme.Dark : ElementTheme.Light;
        Tokens.SetDark(dark);
        if (ModuleGallery.Children.Count > 0) RefreshModuleGallery();
        var bar = AppWindow.TitleBar;
        bar.ButtonForegroundColor = dark ? Colors.White : Colors.Black;
        bar.ButtonHoverForegroundColor = bar.ButtonPressedForegroundColor = bar.ButtonForegroundColor;
        bar.ButtonInactiveForegroundColor = dark ? Color.FromArgb(0x80, 0xFF, 0xFF, 0xFF) : Color.FromArgb(0x80, 0, 0, 0);
        bar.ButtonHoverBackgroundColor = dark ? Color.FromArgb(0x1A, 0xFF, 0xFF, 0xFF) : Color.FromArgb(0x0F, 0, 0, 0);
    }

    // ---- Sidebar ----

    // The sidebar's list scrolls under its footer (the core's state, and an update when there is one). The
    // list is drawn through a mask that fades it out above the footer, over the window's Mica: its own
    // visual stays (input, focus, accessibility) but is not seen; a copy of it (a visual surface) is shown
    // through the mask. The fade follows the footer's top, gliding when the update button comes or goes.
    private const float SidebarFadeDip = 36;   // the fade's height above the footer
    private const float SidebarClearDip = 10;  // the list is gone this far above the footer's top
    private CompositionVisualSurface? _navSurface;
    private SpriteVisual? _navSprite;
    private CompositionLinearGradientBrush? _navMask;
    private float _navFadeTop = -1;

    private void InitSidebarFade()
    {
        var source = ElementCompositionPreview.GetElementVisual(Nav);
        var c = source.Compositor;
        _navSurface = c.CreateVisualSurface();
        _navSurface.SourceVisual = source;
        _navMask = c.CreateLinearGradientBrush();
        _navMask.MappingMode = CompositionMappingMode.Absolute;
        _navMask.ColorStops.Add(c.CreateColorGradientStop(0, Colors.Black));
        _navMask.ColorStops.Add(c.CreateColorGradientStop(1, Colors.Transparent));
        var brush = c.CreateMaskBrush();
        brush.Source = c.CreateSurfaceBrush(_navSurface);
        brush.Mask = _navMask;
        _navSprite = c.CreateSpriteVisual();
        _navSprite.Brush = brush;
        ElementCompositionPreview.SetElementChildVisual(NavHost, _navSprite);
        source.Opacity = 0; // the copy shows it
        NavHost.SizeChanged += (_, _) => UpdateSidebarFade(false);
        SidebarFooter.SizeChanged += (_, _) => UpdateSidebarFade(true);
    }

    private void UpdateSidebarFade(bool animate)
    {
        if (_navSurface == null || _navSprite == null || _navMask == null || NavHost.ActualHeight <= 0) return;
        var size = new Vector2((float)NavHost.ActualWidth, (float)NavHost.ActualHeight);
        _navSurface.SourceSize = size;
        _navSprite.Size = size;
        // The footer's top in the list's coordinates; the list's end can scroll up past it.
        float footerTop = (float)SidebarFooter.TransformToVisual(NavHost).TransformPoint(default).Y;
        float clear = size.Y - footerTop + SidebarClearDip;
        Nav.Padding = new Thickness(0, 0, 12, Math.Max(0, clear + SidebarFadeDip)); // the list's end comes to rest above the fade
        float end = footerTop - SidebarClearDip, start = end - SidebarFadeDip;
        if (!animate || _navFadeTop < 0)
        {
            _navMask.StartPoint = new Vector2(0, start);
            _navMask.EndPoint = new Vector2(0, end);
        }
        else if (Math.Abs(_navFadeTop - start) > 0.5f)
        {
            var c = _navMask.Compositor;
            var ease = c.CreateCubicBezierEasingFunction(new Vector2(0.2f, 0.8f), new Vector2(0.3f, 1f));
            foreach ((string property, float y) in new[] { ("StartPoint", start), ("EndPoint", end) })
            {
                var glide = c.CreateVector2KeyFrameAnimation();
                glide.InsertKeyFrame(1, new Vector2(0, y), ease);
                glide.Duration = TimeSpan.FromMilliseconds(260);
                _navMask.StartAnimation(property, glide);
            }
        }
        _navFadeTop = start;
    }
}
