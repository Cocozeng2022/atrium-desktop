using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Input;
using Windows.System;

namespace Atrium.Settings;

/// <summary>Desktop widgets inspector options.</summary>
public sealed partial class WidgetsInspector : UserControl
{
    private Func<BarSettings>? _settings;
    private Func<bool>? _isLoading;
    private Action? _onWidgetsToggled;
    private Action? _onSideChanged;
    private Action? _onMaterialChanged;
    private Action? _onLocationChanged;
    private Action? _onChanged;
    private bool _syncingLocation;
    private bool _locationLocalized;
    private string _selectedCountryKey = "China";
    private string _selectedRegionKey = "Beijing";
    private WidgetCityEntry? _selectedCityEntry;

    public WidgetsInspector()
    {
        InitializeComponent();
    }

    internal bool WidgetsOn => WidgetsSwitch.IsOn;

    internal void Bind(
        Func<BarSettings> settings,
        Func<bool> isLoading,
        Action onWidgetsToggled,
        Action onSideChanged,
        Action onMaterialChanged,
        Action onLocationChanged,
        Action onChanged)
    {
        _settings = settings;
        _isLoading = isLoading;
        _onWidgetsToggled = onWidgetsToggled;
        _onSideChanged = onSideChanged;
        _onMaterialChanged = onMaterialChanged;
        _onLocationChanged = onLocationChanged;
        _onChanged = onChanged;
    }

    internal void Load(BarSettings s)
    {
        WidgetsSwitch.IsOn = s.Widgets;
        (s.WidgetsOnRight ? WidgetsRight : WidgetsLeft).IsChecked = true;
        (s.WidgetBackdrop == "wallpaper" ? BackdropWallpaper : BackdropDesktop).IsChecked = true;
        (s.WidgetMaterial switch { "dusk" => MaterialDusk, "color" => MaterialColor, _ => MaterialGlass }).IsChecked = true;
        _syncingLocation = true;
        try
        {
            SyncLocationUi(s);
            PopulateCascadePickers(s);
        }
        finally
        {
            _syncingLocation = false;
        }
    }

    private void SyncLocationUi(BarSettings s)
    {
        bool prev = _syncingLocation;
        _syncingLocation = true;
        try
        {
            (s.WidgetLocationMode == "manual" ? LocationManual : LocationAuto).IsChecked = true;
            LocationSummaryText.Text = WidgetLocations.FormatSummary(s, Loc.Chinese, Loc.T("Windows location"));
        }
        finally
        {
            _syncingLocation = prev;
        }
    }

    private void EnsureLocationPanelLocalized()
    {
        if (_locationLocalized) return;
        _locationLocalized = true;
        Loc.Localize(LocationPanel);
    }

    private void OnLocationPanelLoaded(object sender, RoutedEventArgs e) => EnsureLocationPanelLocalized();

    private bool _locationOpen;

    private void SetLocationPanelOpen(bool open)
    {
        if (_locationOpen == open) return;
        _locationOpen = open;
        if (open)
        {
            EnsureLocationPanelLocalized();
            _syncingLocation = true;
            try
            {
                LocationSearchBox.Text = "";
                LocationSearchScroll.Visibility = Visibility.Collapsed;
                LocationCascadePanel.Visibility = Visibility.Visible;
                PopulateCascadePickers(_settings?.Invoke());
            }
            finally
            {
                _syncingLocation = false;
            }
        }
        DisclosureAnimator.Toggle(LocationPanelHost, LocationPanel, LocationChevronRotate, open);
    }

    private void OnLocationButtonClick(object sender, RoutedEventArgs e) =>
        SetLocationPanelOpen(!_locationOpen);

    private void OnWidgetsToggled(object sender, RoutedEventArgs e)
    {
        if (_settings != null && _isLoading?.Invoke() == false)
            _settings().Widgets = WidgetsSwitch.IsOn;
        _onWidgetsToggled?.Invoke();
    }

    private void OnWidgetAlignmentChecked(object sender, RoutedEventArgs e)
    {
        if (_isLoading?.Invoke() != false || _settings == null || sender is not RadioButton { Tag: string tag }) return;
        _settings().WidgetsOnRight = tag == "right";
        _onSideChanged?.Invoke();
    }

    private void OnWidgetMaterialChecked(object sender, RoutedEventArgs e)
    {
        if (_isLoading?.Invoke() != false || _settings == null || sender is not RadioButton { Tag: string tag }) return;
        var s = _settings();
        if (tag == s.WidgetMaterial) return;
        s.WidgetMaterial = tag;
        _onMaterialChanged?.Invoke();
    }

    private void OnWidgetBackdropChecked(object sender, RoutedEventArgs e)
    {
        if (_isLoading?.Invoke() != false || _settings == null || sender is not RadioButton { Tag: string tag }) return;
        _settings().WidgetBackdrop = tag;
        _onChanged?.Invoke();
    }

    private void PopulateCascadePickers(BarSettings? s)
    {
        bool zh = Loc.Chinese;
        var entry = s != null
            ? WidgetLocations.FindEntry(s.WidgetLocationCountry, s.WidgetLocationRegion, s.WidgetLocationCity)
            : null;
        bool customCity = s != null && !string.IsNullOrWhiteSpace(s.WidgetLocationCity) && entry == null;
        if (customCity)
        {
            _selectedCountryKey = "";
            _selectedRegionKey = "";
            _selectedCityEntry = null;
            UpdateCascadeLabels("—", "—", "—", muted: true);
            return;
        }
        string targetCountry = entry?.CountryEn ?? (s?.WidgetLocationCountry is { Length: > 0 } c ? c : "China");
        var countries = WidgetLocations.Countries();
        var country = countries.FirstOrDefault(x =>
            string.Equals(x.CountryEn, targetCountry, StringComparison.OrdinalIgnoreCase) ||
            string.Equals(x.CountryZh, targetCountry, StringComparison.OrdinalIgnoreCase)) ?? countries[0];
        _selectedCountryKey = country.CountryEn;

        string targetRegion = entry?.RegionEn ?? s?.WidgetLocationRegion ?? "";
        var regions = WidgetLocations.Regions(_selectedCountryKey);
        var region = (!string.IsNullOrWhiteSpace(targetRegion)
            ? regions.FirstOrDefault(x =>
                string.Equals(x.RegionEn, targetRegion, StringComparison.OrdinalIgnoreCase) ||
                string.Equals(x.RegionZh, targetRegion, StringComparison.OrdinalIgnoreCase))
            : null) ?? (regions.Count > 0 ? regions[0] : null);
        _selectedRegionKey = region?.RegionEn ?? "";

        string targetCity = entry?.CityEn ?? s?.WidgetLocationCity ?? "";
        var cities = WidgetLocations.Cities(_selectedCountryKey, _selectedRegionKey);
        var city = (!string.IsNullOrWhiteSpace(targetCity)
            ? cities.FirstOrDefault(x =>
                string.Equals(x.CityEn, targetCity, StringComparison.OrdinalIgnoreCase) ||
                string.Equals(x.CityZh, targetCity, StringComparison.OrdinalIgnoreCase))
            : null) ?? (cities.Count > 0 ? cities[0] : null);
        _selectedCityEntry = city;

        UpdateCascadeLabels(country.CountryName(zh), region?.RegionName(zh) ?? "—", city?.CityName(zh) ?? "—", muted: false);
    }

    private void UpdateCascadeLabels(string country, string region, string city, bool muted)
    {
        var brush = Tokens.Brush(muted ? "InkSecondaryBrush" : "InkBrush");
        CountryPickerText.Text = country;
        CountryPickerText.Foreground = brush;
        RegionPickerText.Text = region;
        RegionPickerText.Foreground = brush;
        CityPickerText.Text = city;
        CityPickerText.Foreground = brush;
    }

    private void OnLocationModeChecked(object sender, RoutedEventArgs e)
    {
        if (_syncingLocation || _isLoading?.Invoke() != false || _settings == null || sender is not RadioButton { Tag: string tag })
            return;
        var s = _settings();
        if (tag == "auto")
        {
            if (s.WidgetLocationMode == "auto") return;
            s.WidgetLocationMode = "auto";
            SyncLocationUi(s);
            _onLocationChanged?.Invoke();
            return;
        }
        if (!string.IsNullOrWhiteSpace(s.WidgetLocationCity))
        {
            s.WidgetLocationMode = "manual";
            _syncingLocation = true;
            try
            {
                SyncLocationUi(s);
                PopulateCascadePickers(s);
            }
            finally { _syncingLocation = false; }
            _onLocationChanged?.Invoke();
            return;
        }
        var fallback = _selectedCityEntry ?? WidgetLocations.All[0];
        ApplyEntry(fallback, closePanel: false);
        PopulateCascadePickers(s);
    }

    private void OnCountryPickerClick(object sender, RoutedEventArgs e)
    {
        bool zh = Loc.Chinese;
        var countries = WidgetLocations.Countries();
        var items = countries.Select(c => (
            Label: c.CountryName(zh),
            Selected: string.Equals(c.CountryEn, _selectedCountryKey, StringComparison.OrdinalIgnoreCase),
            OnPick: (Action)(() =>
            {
                var firstCity = WidgetLocations.Regions(c.CountryEn)
                    .SelectMany(r => WidgetLocations.Cities(c.CountryEn, r.RegionEn))
                    .FirstOrDefault();
                if (firstCity == null) return;
                ApplyEntry(firstCity, closePanel: false);
                PopulateCascadePickers(_settings?.Invoke());
            }))).ToList();
        ShowPickerFlyout(CountryPickerButton, items);
    }

    private void OnRegionPickerClick(object sender, RoutedEventArgs e)
    {
        bool zh = Loc.Chinese;
        string countryKey = !string.IsNullOrWhiteSpace(_selectedCountryKey) ? _selectedCountryKey : "China";
        var regions = WidgetLocations.Regions(countryKey);
        var items = regions.Select(r => (
            Label: r.RegionName(zh),
            Selected: string.Equals(r.RegionEn, _selectedRegionKey, StringComparison.OrdinalIgnoreCase),
            OnPick: (Action)(() =>
            {
                var regionCities = WidgetLocations.Cities(countryKey, r.RegionEn);
                if (regionCities.Count == 0) return;
                ApplyEntry(regionCities[0], closePanel: false);
                PopulateCascadePickers(_settings?.Invoke());
            }))).ToList();
        ShowPickerFlyout(RegionPickerButton, items);
    }

    private void OnCityPickerClick(object sender, RoutedEventArgs e)
    {
        bool zh = Loc.Chinese;
        string countryKey = !string.IsNullOrWhiteSpace(_selectedCountryKey) ? _selectedCountryKey : "China";
        var regions = WidgetLocations.Regions(countryKey);
        string regionKey = !string.IsNullOrWhiteSpace(_selectedRegionKey)
            ? _selectedRegionKey
            : (regions.Count > 0 ? regions[0].RegionEn : "");
        var cities = WidgetLocations.Cities(countryKey, regionKey);
        var items = cities.Select(c => (
            Label: c.CityName(zh),
            Selected: _selectedCityEntry != null &&
                      string.Equals(c.CityEn, _selectedCityEntry.CityEn, StringComparison.OrdinalIgnoreCase),
            OnPick: (Action)(() =>
            {
                ApplyEntry(c, closePanel: false);
                PopulateCascadePickers(_settings?.Invoke());
            }))).ToList();
        ShowPickerFlyout(CityPickerButton, items);
    }

    private void ShowPickerFlyout(Button anchor, List<(string Label, bool Selected, Action OnPick)> items)
    {
        if (items.Count == 0) return;
        double itemWidth = Math.Max(200, anchor.ActualWidth - 12);
        var list = new StackPanel { Spacing = 2, Width = itemWidth, Padding = new Thickness(0, 0, 12, 0) };
        var rowStyle = (Style)Application.Current.Resources["MenuRowStyle"];
        var flyout = new Flyout
        {
            Placement = FlyoutPlacementMode.BottomEdgeAlignedLeft,
            FlyoutPresenterStyle = (Style)Resources["LocationFlyoutStyle"],
            Content = list,
        };
        Button? selectedBtn = null;
        foreach (var (label, selected, onPick) in items)
        {
            var grid = new Grid { ColumnSpacing = 8 };
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            grid.Children.Add(new TextBlock
            {
                Text = label,
                FontSize = 13,
                Foreground = Tokens.Brush("InkBrush"),
                TextTrimming = TextTrimming.CharacterEllipsis,
                VerticalAlignment = VerticalAlignment.Center,
            });
            if (selected)
            {
                var check = new IconView
                {
                    Icon = Icon.Check,
                    Size = IconSize.Sm,
                    Foreground = Tokens.Brush("AccentBrush"),
                    VerticalAlignment = VerticalAlignment.Center,
                };
                Grid.SetColumn(check, 1);
                grid.Children.Add(check);
            }
            var btn = new Button
            {
                Style = rowStyle,
                Content = grid,
                HorizontalContentAlignment = HorizontalAlignment.Stretch,
                Background = Tokens.Brush(selected ? "FillBrush" : "TransparentBrush"),
            };
            if (selected)
                selectedBtn ??= btn;
            btn.Click += (_, _) =>
            {
                flyout.Hide();
                onPick();
            };
            list.Children.Add(btn);
        }
        flyout.Opened += (_, _) => selectedBtn?.StartBringIntoView();
        flyout.ShowAt(anchor);
    }

    private void OnLocationSearchChanged(object sender, TextChangedEventArgs e)
    {
        string query = LocationSearchBox.Text.Trim();
        LocationSearchList.Children.Clear();
        if (query.Length == 0)
        {
            LocationSearchScroll.Visibility = Visibility.Collapsed;
            LocationCascadePanel.Visibility = Visibility.Visible;
            return;
        }
        LocationSearchScroll.Visibility = Visibility.Visible;
        LocationCascadePanel.Visibility = Visibility.Collapsed;
        bool zh = Loc.Chinese;
        var matches = WidgetLocations.Search(query);
        foreach (var item in matches)
            LocationSearchList.Children.Add(BuildSearchResultButton(item, zh));
        bool exact = matches.Any(m => string.Equals(m.CityEn, query, StringComparison.OrdinalIgnoreCase) ||
                                      string.Equals(m.CityZh, query, StringComparison.OrdinalIgnoreCase));
        if (!exact)
            LocationSearchList.Children.Add(BuildCustomCityButton(query));
    }

    private void OnLocationSearchKeyDown(object sender, KeyRoutedEventArgs e)
    {
        if (e.Key != VirtualKey.Enter)
            return;
        string query = LocationSearchBox.Text.Trim();
        if (query.Length == 0)
            return;
        var exact = WidgetLocations.All.FirstOrDefault(m =>
            string.Equals(m.CityEn, query, StringComparison.OrdinalIgnoreCase) ||
            string.Equals(m.CityZh, query, StringComparison.OrdinalIgnoreCase));
        if (exact != null)
            ApplyEntry(exact, closePanel: true);
        else
            ApplyCustomCity(query, closePanel: true);
        e.Handled = true;
    }

    private Button BuildSearchResultButton(WidgetCityEntry entry, bool zh)
    {
        var title = new TextBlock
        {
            Text = entry.CityName(zh),
            FontSize = 13,
            Foreground = Tokens.Brush("InkBrush"),
            TextTrimming = TextTrimming.CharacterEllipsis,
        };
        string subText = string.Equals(entry.RegionName(zh), entry.CityName(zh), StringComparison.OrdinalIgnoreCase)
            ? entry.CountryName(zh)
            : $"{entry.RegionName(zh)} · {entry.CountryName(zh)}";
        var sub = new TextBlock
        {
            Text = subText,
            FontSize = 12,
            Foreground = Tokens.Brush("InkSecondaryBrush"),
            TextTrimming = TextTrimming.CharacterEllipsis,
        };
        var stack = new StackPanel { Spacing = 1, Children = { title, sub } };
        var btn = new Button
        {
            Style = (Style)Application.Current.Resources["MenuRowStyle"],
            Content = stack,
            HorizontalContentAlignment = HorizontalAlignment.Left,
        };
        btn.Click += (_, _) => ApplyEntry(entry, closePanel: true);
        return btn;
    }

    private Button BuildCustomCityButton(string query)
    {
        var title = new TextBlock
        {
            Text = Loc.F("Use “{0}”", query),
            FontSize = 13,
            Foreground = Tokens.Brush("AccentBrush"),
            TextTrimming = TextTrimming.CharacterEllipsis,
        };
        var sub = new TextBlock { Text = Loc.T("Custom city"), FontSize = 12, Foreground = Tokens.Brush("InkSecondaryBrush") };
        var stack = new StackPanel { Spacing = 1, Children = { title, sub } };
        var btn = new Button
        {
            Style = (Style)Application.Current.Resources["MenuRowStyle"],
            Content = stack,
            HorizontalContentAlignment = HorizontalAlignment.Left,
        };
        btn.Click += (_, _) => ApplyCustomCity(query, closePanel: true);
        return btn;
    }

    private void ApplyEntry(WidgetCityEntry entry, bool closePanel)
    {
        if (_settings == null || _isLoading?.Invoke() != false)
            return;
        var s = _settings();
        s.WidgetLocationMode = "manual";
        s.WidgetLocationCountry = entry.CountryEn;
        s.WidgetLocationRegion = entry.RegionEn;
        s.WidgetLocationCity = entry.CityEn;
        s.WidgetLocationCoords = WidgetLocations.FormatCoords(entry.Lat, entry.Lon);
        s.WidgetLocationTimezone = entry.TimeZoneId;
        SyncLocationUi(s);
        if (closePanel)
            SetLocationPanelOpen(false);
        _onLocationChanged?.Invoke();
    }

    private void ApplyCustomCity(string city, bool closePanel)
    {
        if (_settings == null || _isLoading?.Invoke() != false)
            return;
        var s = _settings();
        s.WidgetLocationMode = "manual";
        s.WidgetLocationCountry = "";
        s.WidgetLocationRegion = "";
        s.WidgetLocationCity = city.Trim();
        s.WidgetLocationCoords = "";
        s.WidgetLocationTimezone = "";
        SyncLocationUi(s);
        if (closePanel)
            SetLocationPanelOpen(false);
        _onLocationChanged?.Invoke();
    }
}
