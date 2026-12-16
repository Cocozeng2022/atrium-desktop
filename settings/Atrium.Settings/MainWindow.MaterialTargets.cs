using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;

namespace Atrium.Settings;

// The material page adjusts the global material or one surface's: the taskbar's, the start menu's,
// Launchpad's, Spotlight's or the widgets'. A surface takes the global material until “Use the global
// material” is turned off; it then has its own, starting from the global one. The preview is the
// surface chosen: the bar (the global material and the taskbar), the start menu's, Launchpad's or
// Spotlight's scene, or the widget map, the last four lent by their own pages while this one shows.
public sealed partial class MainWindow
{
    private const int MaterialPage = 0, WidgetsPage = 4, StartPage = 10;

    private MaterialSurface _materialSurface = MaterialSurface.Global;
    private FrameworkElement? _lent;
    private Panel? _lentFrom;
    private int _lentAt;

    // The settings whose material the page shows: the global material, or the chosen surface's
    // (the global one while it uses that).
    private BarSettings MaterialView =>
        _materialSurface == MaterialSurface.Global ? CurrentSettings : CurrentSettings.ForSurface(_materialSurface);

    private bool FollowsGlobal => _materialSurface != MaterialSurface.Global && CurrentSettings.Materials[(int)_materialSurface] == null;

    // An edit of the page's material: the global one, or the chosen surface's own.
    private void EditMaterial(Action<BarSettings> edit)
    {
        if (_materialSurface == MaterialSurface.Global)
        {
            edit(CurrentSettings);
            return;
        }
        var view = CurrentSettings.ForSurface(_materialSurface);
        edit(view);
        CurrentSettings.Materials[(int)_materialSurface] = view.GlobalMaterial;
    }

    private static int ScenePage(MaterialSurface surface) => surface switch
    {
        MaterialSurface.Start => StartPage,
        MaterialSurface.Launchpad => LaunchpadPage,
        MaterialSurface.Spotlight => SpotlightPage,
        _ => -1,
    };

    // The page whose scene the material page shows now; -1: none.
    private int MaterialScenePage => _page == MaterialPage ? ScenePage(_materialSurface) : -1;

    private bool WidgetMapShown => _page == WidgetsPage || (_page == MaterialPage && _materialSurface == MaterialSurface.Widgets);

    private bool HeroShown(int page) => page is 1 or 2 || (page == MaterialPage && _materialSurface is MaterialSurface.Global or MaterialSurface.Taskbar);

    private void OnMaterialTargetChecked(object sender, RoutedEventArgs e)
    {
        if (sender is not RadioButton { Tag: string tag } || !Enum.TryParse(tag, out MaterialSurface surface) || surface == _materialSurface) return;
        _materialSurface = surface;
        LoadMaterialControls();
        if (_windowLoaded && _page == MaterialPage)
        {
            ShowMaterialPreview();
            UpdateCustomSwatch();
        }
    }

    private void OnFollowGlobalToggled(object sender, RoutedEventArgs e)
    {
        if (_loading || _materialSurface == MaterialSurface.Global) return;
        // Give the surface its own material starting from what it currently shows,
        // which for every surface (Popup included) is the global material until set.
        CurrentSettings.Materials[(int)_materialSurface] = FollowGlobalSwitch.IsOn ? null : CurrentSettings.MaterialFor(_materialSurface);
        LoadMaterialControls();
        Changed();
    }

    // The material's controls for the chosen surface; dimmed while it uses the global material.
    private void LoadMaterialControls()
    {
        bool was = _loading;
        _loading = true;
        var view = MaterialView;
        foreach (var (d, card) in _rows)
            if (d.Material) card.SetValue(d.Get(view));
        (view.Preset switch { "liquid" => PresetLiquid, "frosted" => PresetFrosted, _ => PresetCustom }).IsChecked = true;
        TintPicker.Color = TintColor(view.Tint);
        ShowTint();
        bool global = _materialSurface == MaterialSurface.Global, follows = FollowsGlobal;
        FollowGlobalSwitch.Visibility = global ? Visibility.Collapsed : Visibility.Visible;
        FollowGlobalSwitch.IsOn = follows;
        MaterialGlobalNote.Visibility = global ? Visibility.Visible : Visibility.Collapsed;
        foreach (var part in new FrameworkElement[] { MainMaterial, SideMaterial })
        {
            part.Opacity = follows ? Design.ControlDisabledContent : 1;
            part.IsHitTestVisible = !follows;
        }
        _loading = was;
    }

    // The chosen surface's preview: the bar, or a stage lent by its page.
    private void ShowMaterialPreview()
    {
        ReturnLent();
        LeaveModulePages();
        bool hero = HeroShown(MaterialPage);
        HeroBlock.Visibility = hero ? Visibility.Visible : Visibility.Collapsed;
        Loupe.Visibility = hero && LoupeSwitch.IsOn ? Visibility.Visible : Visibility.Collapsed;
        int scenePage = ScenePage(_materialSurface);
        if (scenePage >= 0 && SceneFor(scenePage) is { } scene && StageOf(scenePage) is { } stage)
        {
            Lend(stage);
            scene.Enter();
        }
        else if (_materialSurface == MaterialSurface.Widgets)
        {
            Lend(WidgetMapBlock);
            ShowWidgetMap();
        }
        else
        {
            UpdateHero();
        }
    }

    private Border? StageOf(int page) => page switch
    {
        StartPage => StartStage,
        LaunchpadPage => _lpStage,
        SpotlightPage => _spStage,
        _ => null,
    };

    // Moves `element` from its page into the material page, until ReturnLent.
    private void Lend(FrameworkElement element)
    {
        if (element.Parent is not Panel from) return;
        _lentFrom = from;
        _lentAt = from.Children.IndexOf(element);
        from.Children.RemoveAt(_lentAt);
        MaterialStageHost.Children.Add(element);
        MaterialStageHost.Visibility = Visibility.Visible;
        ContinuousCorners.Install(element); // as its own page would, were it never shown yet
        _lent = element;
    }

    private void ReturnLent()
    {
        MaterialStageHost.Visibility = Visibility.Collapsed;
        if (_lent == null || _lentFrom == null) return;
        MaterialStageHost.Children.Remove(_lent);
        _lentFrom.Children.Insert(Math.Min(_lentAt, _lentFrom.Children.Count), _lent);
        _lent = null;
        _lentFrom = null;
    }
}
