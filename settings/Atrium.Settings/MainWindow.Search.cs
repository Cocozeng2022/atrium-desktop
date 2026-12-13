using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Windows.System;

namespace Atrium.Settings;

public sealed partial class MainWindow
{
    private sealed record SettingLink(int Page, FrameworkElement Target, string Title, string PageTitle, string Path);
    private readonly List<SettingLink> _settingsIndex = [];
    private SettingLink[] _matches = [];
    private int _searchSelected = -1;

    private Brush SearchBrush(string key)
    {
        var res = Application.Current.Resources;
        string theme = RootGrid.ActualTheme == ElementTheme.Dark ? "Dark" : "Light";
        if (res.ThemeDictionaries.TryGetValue(theme, out object? dict) && dict is ResourceDictionary rd &&
            rd.TryGetValue(key, out object? themed) && themed is Brush tb)
        {
            return tb;
        }
        return (Brush)res[key];
    }

    private void FocusSettingsSearch(KeyboardAccelerator sender, KeyboardAcceleratorInvokedEventArgs args)
    {
        args.Handled = SettingsSearch.Focus(FocusState.Keyboard);
        if (SettingsSearch.Text.Length > 0) SettingsSearch.SelectAll();
    }

    // Read the logical children once. Collapsed pages do not always have a visual tree yet.
    private void IndexSettings()
    {
        string[] pages = PageTitles;
        var resources = Application.Current.Resources;
        var row = (Style)resources["RowTitleStyle"];
        var section = (Style)resources["SectionStyle"];
        void Add(int page, FrameworkElement element, string key)
        {
            if (string.IsNullOrWhiteSpace(key)) return;
            string title = Loc.T(key);
            string path = title == pages[page] ? title : $"{title}  ·  {pages[page]}";
            if (_settingsIndex.Any(x => x.Path == path)) return;
            _settingsIndex.Add(new(page, element, title, pages[page], path));
        }
        void Visit(int page, FrameworkElement e)
        {
            switch (e)
            {
                case ToggleTile tile:
                    Add(page, tile.Switch, tile.Title);
                    break;
                case SliderTile slider:
                    Add(page, slider.SearchTarget, slider.SearchTitle);
                    break;
                case TextBlock text when text.Style == row || text.Style == section:
                    Add(page, text, text.Text);
                    break;
                case ComboBox combo:
                    Add(page, combo, AutomationProperties.GetName(combo));
                    break;
                case Panel panel when panel is not Canvas:
                    foreach (var child in panel.Children.OfType<FrameworkElement>()) Visit(page, child);
                    break;
                case Border { Child: FrameworkElement inner }: Visit(page, inner); break;
                case UserControl { Content: FrameworkElement content }: Visit(page, content); break;
                case ScrollViewer { Content: FrameworkElement scroll }: Visit(page, scroll); break;
            }
        }
        for (int i = 0; i < pages.Length; i++)
        {
            Add(i, _mains[i], pages[i]);
            if (i == 8) continue;
            Visit(i, _mains[i]);
            if (_sides[i] is { } side) Visit(i, side);
        }
    }

    private void OnSettingsSearchChanged(object sender, TextChangedEventArgs args)
    {
        string query = SettingsSearch.Text.Trim();
        if (query.Length == 0)
        {
            CloseSettingsSearch(clearText: false);
            return;
        }
        _matches = FindSettings(query);
        _searchSelected = _matches.Length > 0 ? 0 : -1;
        RenderSettingsSearchResults();
        Nav.Visibility = Visibility.Collapsed;
        SettingsSearchScroll.Visibility = Visibility.Visible;
    }

    private void OnSettingsSearchKeyDown(object sender, KeyRoutedEventArgs e)
    {
        if (e.Key == VirtualKey.Escape)
        {
            CloseSettingsSearch(clearText: true);
            e.Handled = true;
            return;
        }
        if (_matches.Length == 0) return;
        if (e.Key == VirtualKey.Down)
        {
            _searchSelected = (_searchSelected + 1) % _matches.Length;
            UpdateSearchSelectionVisuals();
            e.Handled = true;
        }
        else if (e.Key == VirtualKey.Up)
        {
            _searchSelected = (_searchSelected - 1 + _matches.Length) % _matches.Length;
            UpdateSearchSelectionVisuals();
            e.Handled = true;
        }
        else if (e.Key == VirtualKey.Enter)
        {
            int idx = _searchSelected >= 0 && _searchSelected < _matches.Length ? _searchSelected : 0;
            NavigateToSetting(_matches[idx]);
            e.Handled = true;
        }
    }

    private void RenderSettingsSearchResults()
    {
        SettingsSearchList.Children.Clear();
        if (_matches.Length == 0)
        {
            SettingsSearchEmpty.Text = Loc.T("No matching settings");
            SettingsSearchEmpty.Visibility = Visibility.Visible;
            return;
        }
        SettingsSearchEmpty.Visibility = Visibility.Collapsed;
        for (int i = 0; i < _matches.Length; i++)
        {
            int index = i;
            var hit = _matches[i];
            var row = new ContinuousSurface
            {
                CornerRadius = new CornerRadius(14),
                Padding = new Thickness(12, 7, 12, 7),
                MinHeight = 36,
            };
            var stack = new StackPanel { Spacing = 1 };
            stack.Children.Add(new TextBlock
            {
                Text = hit.Title,
                FontSize = 13.5,
                TextTrimming = TextTrimming.CharacterEllipsis,
            });
            if (hit.Title != hit.PageTitle)
            {
                stack.Children.Add(new TextBlock
                {
                    Text = hit.PageTitle,
                    FontSize = 11.5,
                    TextTrimming = TextTrimming.CharacterEllipsis,
                });
            }
            row.Children.Add(stack);
            row.PointerEntered += (_, _) =>
            {
                _searchSelected = index;
                UpdateSearchSelectionVisuals();
            };
            row.PointerPressed += (_, ev) =>
            {
                ev.Handled = true;
                NavigateToSetting(hit);
            };
            SettingsSearchList.Children.Add(row);
        }
        UpdateSearchSelectionVisuals();
        SettingsSearchScroll.ChangeView(null, 0, null, disableAnimation: true);
    }

    private void UpdateSearchSelectionVisuals()
    {
        var selectedFill = SearchBrush("HoverBrush");
        var ink = SearchBrush("InkBrush");
        var sub = SearchBrush("InkSecondaryBrush");
        var transparent = SearchBrush("TransparentBrush");
        for (int i = 0; i < SettingsSearchList.Children.Count; i++)
        {
            if (SettingsSearchList.Children[i] is not ContinuousSurface row || row.Children.Count == 0 || row.Children[0] is not StackPanel stack)
            {
                continue;
            }
            bool selected = i == _searchSelected;
            row.Paint = selected ? selectedFill : transparent;
            if (stack.Children.Count > 0 && stack.Children[0] is TextBlock title)
            {
                title.Foreground = ink;
            }
            if (stack.Children.Count > 1 && stack.Children[1] is TextBlock page)
            {
                page.Foreground = sub;
            }
            if (selected)
            {
                row.StartBringIntoView(new BringIntoViewOptions { AnimationDesired = false });
            }
        }
    }

    private void CloseSettingsSearch(bool clearText)
    {
        SettingsSearchScroll.Visibility = Visibility.Collapsed;
        Nav.Visibility = Visibility.Visible;
        _matches = [];
        _searchSelected = -1;
        SettingsSearchList.Children.Clear();
        SettingsSearchEmpty.Visibility = Visibility.Collapsed;
        if (clearText && SettingsSearch.Text.Length > 0)
        {
            SettingsSearch.Text = "";
        }
    }

    private SettingLink[] FindSettings(string query)
    {
        if (_settingsIndex.Count == 0) IndexSettings();
        string[] words = query.Split(' ', StringSplitOptions.RemoveEmptyEntries);
        const StringComparison Comparison = StringComparison.OrdinalIgnoreCase;
        return [.. _settingsIndex.Where(x => words.All(w => x.Path.Contains(w, Comparison)))
            .OrderByDescending(x => x.Title.Equals(query, Comparison))
            .ThenByDescending(x => x.Title.StartsWith(query, Comparison))
            .ThenByDescending(x => x.Title.Contains(query, Comparison))];
    }

    private void NavigateToSetting(SettingLink hit)
    {
        CloseSettingsSearch(clearText: true);
        SelectPage(hit.Page);
        DispatcherQueue.TryEnqueue(() =>
        {
            if (_page != hit.Page) return;
            RootGrid.UpdateLayout();
            var target = hit.Target;
            if (target is Control control) control.Focus(FocusState.Keyboard);
            target.StartBringIntoView(new BringIntoViewOptions { VerticalAlignmentRatio = 0.4, AnimationDesired = false });
        });
    }
}
