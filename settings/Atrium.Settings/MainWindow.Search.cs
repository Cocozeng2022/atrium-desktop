using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;

namespace Atrium.Settings;

public sealed partial class MainWindow
{
    private sealed record SettingLink(int Page, FrameworkElement Target, string Title, string Path);
    private readonly List<SettingLink> _settingsIndex = [];
    private SettingLink[] _matches = [];

    private void FocusSettingsSearch(KeyboardAccelerator sender, KeyboardAcceleratorInvokedEventArgs args)
    {
        args.Handled = SettingsSearch.Focus(FocusState.Keyboard);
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
            _settingsIndex.Add(new(page, element, title, path));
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

    private void OnSettingsSearchChanged(AutoSuggestBox sender, AutoSuggestBoxTextChangedEventArgs args)
    {
        if (args.Reason != AutoSuggestionBoxTextChangeReason.UserInput) return;
        string query = sender.Text.Trim();
        if (query.Length == 0)
        {
            _matches = [];
            sender.ItemsSource = null;
            sender.IsSuggestionListOpen = false;
            return;
        }
        _matches = FindSettings(query);
        string[] results = _matches.Length == 0 ? [Loc.T("No matching settings")] : [.. _matches.Select(x => x.Path)];
        sender.ItemsSource = results;
        sender.IsSuggestionListOpen = true;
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

    private void OnSettingsQuery(AutoSuggestBox sender, AutoSuggestBoxQuerySubmittedEventArgs args)
    {
        var hit = args.ChosenSuggestion is string chosen ? _matches.FirstOrDefault(x => x.Path == chosen) : _matches.FirstOrDefault();
        if (hit == null) return;
        sender.IsSuggestionListOpen = false;
        sender.Text = "";
        sender.ItemsSource = null;
        _matches = [];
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
