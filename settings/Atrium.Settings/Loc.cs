using System.Globalization;
using System.Text.Json.Nodes;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Documents;
using Microsoft.UI.Xaml.Media;

namespace Atrium.Settings;

// The settings window's language (SETTINGS-PROTOCOL: `language`). English is
// the source language: XAML and code name English strings, and Loc.T() looks
// up a locale file. A missing translation falls back to English. The window is
// recreated after a language change, so statics never cache a stale language.
internal static class Loc
{
    private static readonly Dictionary<string, string> Strings = new(StringComparer.Ordinal);
    private static readonly Dictionary<string, Dictionary<string, string>> Plurals = new(StringComparer.Ordinal);
    private static readonly Dictionary<string, string> Legacy = new(StringComparer.Ordinal);
    private static bool _legacyLoaded;
    private static readonly Lock Sync = new();

    public static string Tag { get; private set; } = "en";
    // Date and lunar layouts are Chinese or Latin; the Latin branch is also
    // the fallback for a language whose dates are not translated yet.
    public static bool English => !Chinese;
    public static bool Chinese => Tag.StartsWith("zh", StringComparison.OrdinalIgnoreCase);
    public static CultureInfo DateCulture => CultureInfo.GetCultureInfo(Chinese ? "zh-CN" : "en-US");

    // The picker: manifest order, with the source language first.
    public static List<(string Tag, string Name)> Languages =>
        field ??= LoadManifest();

    // "auto" follows Windows' UI language (Chinese -> zh-Hans, anything else ->
    // en); any other value names a locale file. Unknown values fall back to en.
    public static void Apply(string? setting)
    {
        lock (Sync)
        {
            Tag = NormalizeTag(setting);
            Strings.Clear();
            Plurals.Clear();
            if (Tag != "en" && !LoadLocale(Tag))
                Tag = "en";
            LoadLegacy();
        }
    }

    // The saved choice, read before the window is built.
    public static void Load()
    {
        string setting = "auto";
        try
        {
            if (JsonNode.Parse(File.ReadAllText(CoreClient.SettingsPath)) is JsonObject o &&
                o["language"] is JsonValue v && v.TryGetValue(out string? text) && !string.IsNullOrWhiteSpace(text))
            {
                setting = text;
            }
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or System.Text.Json.JsonException) { }
        Apply(setting);
    }

    public static string T(string key, string? context = null)
    {
        lock (Sync)
        {
            if (string.IsNullOrEmpty(key))
                return key;
            if (Find(key, context) is { } text)
                return text;
            if (Legacy.TryGetValue(key, out string? english))
            {
                if (Tag == "en")
                    return english;
                if (Find(english, context) is { } localized)
                    return localized;
                return english;
            }
            return key;
        }
    }

    public static string F(string key, params object?[] args)
    {
        lock (Sync)
        {
            string translated = T(key);
            string source = Legacy.TryGetValue(key, out string? english) && LocalizationValidation.ManagedMatches(key, english) ? english : key;
            string format = LocalizationValidation.ManagedMatches(source, translated) ? translated : source;
            try { return string.Format(format, args); }
            catch (FormatException) { return string.Format(source, args); }
        }
    }

    // Selects one/other from a plural entry and substitutes {0} with `count`.
    public static string Plural(string key, int count, string? context = null)
    {
        lock (Sync)
        {
            string source = Legacy.TryGetValue(key, out string? english) && LocalizationValidation.CountMatches(key, english) ? english : key;
            var forms = FindPlural(source, context) ?? FindPlural(source, null);
            string text;
            if (forms != null && forms.TryGetValue(count == 1 ? "one" : "other", out string? chosen))
                text = chosen;
            else if (forms != null && forms.TryGetValue("other", out string? other))
                text = other;
            else
                text = T(key, context);
            if (!LocalizationValidation.CountMatches(source, text)) text = source;
            return string.Format(CultureInfo.InvariantCulture, text, count);
        }
    }

    private static string? Find(string key, string? context)
    {
        if (!string.IsNullOrEmpty(context) && Strings.TryGetValue($"{key}#{context}", out string? qualified))
            return qualified;
        return Strings.TryGetValue(key, out string? plain) ? plain : null;
    }

    private static Dictionary<string, string>? FindPlural(string key, string? context)
    {
        if (!string.IsNullOrEmpty(context) && Plurals.TryGetValue($"{key}#{context}", out var qualified))
            return qualified;
        return Plurals.TryGetValue(key, out var plain) ? plain : null;
    }

    private static string NormalizeTag(string? setting)
    {
        if (string.IsNullOrWhiteSpace(setting) || setting.Equals("auto", StringComparison.OrdinalIgnoreCase))
            return CultureInfo.CurrentUICulture.TwoLetterISOLanguageName == "zh" ? "zh-Hans" : "en";
        if (!LocalizationValidation.ValidTag(setting)) return "en";
        string tag = setting.ToLowerInvariant();
        return tag is "zh" or "zh-hans" ? "zh-Hans" : tag;
    }

    private static string LocaleDir()
    {
        string current = AppContext.BaseDirectory;
        for (int i = 0; i < 8; i++)
        {
            string candidate = Path.Combine(current, "locales");
            if (File.Exists(Path.Combine(candidate, "manifest.json")))
                return candidate;
            var parent = Directory.GetParent(current);
            if (parent == null)
                break;
            current = parent.FullName;
        }
        return Path.Combine(AppContext.BaseDirectory, "locales");
    }

    private static bool LoadLocale(string tag)
    {
        try
        {
            string path = Path.Combine(LocaleDir(), tag + ".json");
            if (!File.Exists(path)) return false;
            string json = ReadResource(path);
            if (LocalizationValidation.DuplicateKeys(json).Length != 0 || JsonNode.Parse(json) is not JsonObject root ||
                root["strings"] is not JsonObject strings)
            {
                return false;
            }

            foreach (var (key, value) in strings)
            {
                if (value is JsonValue v && v.TryGetValue(out string? text) && !string.IsNullOrEmpty(text) && !text.Contains('\0'))
                {
                    Strings[key] = text;
                }
                else if (value is JsonObject forms)
                {
                    var plural = new Dictionary<string, string>(StringComparer.Ordinal);
                    foreach (var (form, formValue) in forms)
                    {
                        if (formValue is JsonValue fv && fv.TryGetValue(out string? formText) && !string.IsNullOrEmpty(formText) && !formText.Contains('\0'))
                            plural[form] = formText;
                    }

                    if (plural.ContainsKey("other"))
                        Plurals[key] = plural;
                }
            }
            return Strings.Count > 0 || Plurals.Count > 0;
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or System.Text.Json.JsonException or ArgumentException)
        {
            Strings.Clear();
            Plurals.Clear();
            return false;
        }
    }

    private static string ReadResource(string path)
    {
        if (new FileInfo(path).Length > 2 * 1024 * 1024) throw new IOException("Locale file is too large.");
        return File.ReadAllText(path, new System.Text.UTF8Encoding(false, true));
    }

    private static void LoadLegacy()
    {
        if (_legacyLoaded)
            return;
        try
        {
            string path = Path.Combine(LocaleDir(), "legacy.json");
            if (File.Exists(path) && JsonNode.Parse(ReadResource(path)) is JsonObject root &&
                root["strings"] is JsonObject strings)
            {
                foreach (var (key, value) in strings)
                {
                    if (value is JsonValue v && v.TryGetValue(out string? text) && !string.IsNullOrEmpty(text) && !text.Contains('\0'))
                        Legacy[key] = text;
                }
            }
            _legacyLoaded = true;
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or System.Text.Json.JsonException or ArgumentException) { }
    }

    private static List<(string Tag, string Name)> LoadManifest()
    {
        var languages = new List<(string Tag, string Name)> { ("en", "English"), ("zh-Hans", "简体中文") };
        try
        {
            string path = Path.Combine(LocaleDir(), "manifest.json");
            if (File.Exists(path) && JsonNode.Parse(ReadResource(path)) is JsonObject root &&
                root["languages"] is JsonArray list)
            {
                var found = new List<(string Tag, string Name)>();
                foreach (var entry in list)
                {
                    if (entry is JsonObject language &&
                        language["tag"] is JsonValue tagValue && tagValue.TryGetValue(out string? tag) &&
                        language["name"] is JsonValue nameValue && nameValue.TryGetValue(out string? name) &&
                        tag != null && LocalizationValidation.ValidTag(tag) && !string.IsNullOrWhiteSpace(name) &&
                        !found.Any(item => item.Tag.Equals(tag, StringComparison.OrdinalIgnoreCase)))
                    {
                        found.Add((tag, name));
                    }
                }
                if (found.Count > 0)
                    languages = found;
            }
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or System.Text.Json.JsonException or ArgumentException) { }
        return languages;
    }

    // Tag for a element whose text is a name, not a phrase (a type style, a token): Localize leaves it as it is.
    public static readonly object Verbatim = new();

    public static void Localize(DependencyObject root)
    {
        if (Tag == "en" || root is FrameworkElement { Tag: var tag } && ReferenceEquals(tag, Verbatim)) return;
        ApplyTo(root);
        if (root is Button { Flyout: { } buttonFlyout })
            LocalizeFlyout(buttonFlyout);
        if (root is FrameworkElement { ContextFlyout: { } contextFlyout })
            LocalizeFlyout(contextFlyout);
        int children = VisualTreeHelper.GetChildrenCount(root);
        if (children > 0)
        {
            for (int i = 0; i < children; i++)
                Localize(VisualTreeHelper.GetChild(root, i));
            return;
        }
        // Collapsed pages and panels have no visual tree before Loaded: walk logical children.
        switch (root)
        {
            case UserControl uc when uc is not ToggleTile && uc.Content is DependencyObject ucChild:
                Localize(ucChild);
                break;
            case Border border when border.Child is DependencyObject borderChild:
                Localize(borderChild);
                break;
            case Panel panel:
                foreach (var child in panel.Children)
                    Localize(child);
                break;
            case ContentPresenter presenter when presenter.Content is DependencyObject presenterChild:
                Localize(presenterChild);
                break;
        }
    }

    public static void LocalizeTemplateControls(DependencyObject root)
    {
        if (Tag == "en") return;
        int children = VisualTreeHelper.GetChildrenCount(root);
        if (children > 0)
        {
            for (int i = 0; i < children; i++)
                LocalizeTemplateChild(VisualTreeHelper.GetChild(root, i));
            return;
        }
        switch (root)
        {
            case Border border when border.Child is DependencyObject borderChild:
                LocalizeTemplateChild(borderChild);
                break;
            case Panel panel:
                foreach (var child in panel.Children)
                    LocalizeTemplateChild(child);
                break;
        }
    }

    private static void LocalizeTemplateChild(DependencyObject child)
    {
        switch (child)
        {
            case ComboBox combo:
                LocalizeComboBox(combo);
                ApplyMetadata(combo);
                break;
            case ContentControl control:
                ApplyMetadata(control);
                if (control is Button { Flyout: { } buttonFlyout })
                    LocalizeFlyout(buttonFlyout);
                break;
            default:
                LocalizeTemplateControls(child);
                break;
        }
    }

    private static void LocalizeFlyout(FlyoutBase flyout)
    {
        switch (flyout)
        {
            case Flyout { Content: DependencyObject content }:
                Localize(content);
                break;
            case MenuFlyout menu:
                LocalizeMenuItems(menu.Items);
                break;
        }
    }

    private static void LocalizeMenuItems(IList<MenuFlyoutItemBase> items)
    {
        foreach (var item in items)
        {
            ApplyTo(item);
            if (item is MenuFlyoutSubItem sub)
                LocalizeMenuItems(sub.Items);
        }
    }

    private static void LocalizeComboBox(ComboBox combo)
    {
        if (combo.Header is string comboHeader) combo.Header = T(comboHeader);
        if (!string.IsNullOrEmpty(combo.PlaceholderText)) combo.PlaceholderText = T(combo.PlaceholderText);
        for (int i = 0; i < combo.Items.Count; i++)
        {
            if (combo.Items[i] is not ComboBoxItem item) continue;
            if (item.Content is string itemText && !string.IsNullOrEmpty(itemText))
                item.Content = T(itemText);
            ApplyMetadata(item);
        }
        if (combo.SelectedIndex >= 0 && combo.SelectedIndex < combo.Items.Count &&
            combo.Items[combo.SelectedIndex] is ComboBoxItem { Content: string selectedText } &&
            FindVisualChild<ContentPresenter>(combo, "ContentPresenter") is { } presenter &&
            !Equals(presenter.Content, selectedText))
        {
            presenter.Content = selectedText;
        }
    }

    private static T? FindVisualChild<T>(DependencyObject parent, string? name = null) where T : FrameworkElement
    {
        for (int i = 0, n = VisualTreeHelper.GetChildrenCount(parent); i < n; i++)
        {
            var child = VisualTreeHelper.GetChild(parent, i);
            if (child is T match && (name == null || string.Equals(match.Name, name, StringComparison.Ordinal)))
                return match;
            if (FindVisualChild<T>(child, name) is { } nested)
                return nested;
        }
        return null;
    }

    private static void TranslateInlines(InlineCollection inlines)
    {
        foreach (var inline in inlines)
        {
            if (inline is Run run && !string.IsNullOrEmpty(run.Text))
                run.Text = T(run.Text);
            else if (inline is Span span)
                TranslateInlines(span.Inlines);
        }
    }

    private static void ApplyTo(DependencyObject d)
    {
        switch (d)
        {
            // Run by run: setting Text would replace the inlines, and code that
            // keeps a named Run (a slider's value) would go on updating a detached one.
            case TextBlock text when text.Inlines.Count > 0:
                TranslateInlines(text.Inlines);
                break;
            case TextBlock text when !string.IsNullOrEmpty(text.Text):
                text.Text = T(text.Text);
                break;
            case Run run when !string.IsNullOrEmpty(run.Text):
                run.Text = T(run.Text);
                break;
            case ToggleSwitch toggle:
                if (toggle.Header is string header) toggle.Header = T(header);
                if (toggle.OnContent is string on) toggle.OnContent = T(on);
                if (toggle.OffContent is string off) toggle.OffContent = T(off);
                break;
            case ComboBox combo:
                LocalizeComboBox(combo);
                break;
            case TextBox box:
                if (box.Header is string boxHeader) box.Header = T(boxHeader);
                if (!string.IsNullOrEmpty(box.PlaceholderText)) box.PlaceholderText = T(box.PlaceholderText);
                break;
            case ToggleTile tile:
                tile.Title = T(tile.Title);
                if (!string.IsNullOrWhiteSpace(tile.Note)) tile.Note = T(tile.Note);
                tile.SwitchName = T(tile.SwitchName);
                break;
            case NavLabel nav:
                nav.Text = T(nav.Text);
                break;
            case ContentControl content when content.Content is string text2 && !string.IsNullOrEmpty(text2):
                content.Content = T(text2);
                break;
            // A RadioButton's card (the presets) is not in the visual tree until
            // its template is applied: translate the content object directly.
            case ContentControl content2 when content2.Content is DependencyObject child:
                Localize(child);
                break;
            case MenuFlyoutItem item:
                item.Text = T(item.Text);
                break;
            case MenuFlyoutSubItem sub:
                sub.Text = T(sub.Text);
                break;
        }
        ApplyMetadata(d);
    }

    private static void ApplyMetadata(DependencyObject d)
    {
        if (ToolTipService.GetToolTip(d) is string tip)
        {
            string? resolved = string.IsNullOrWhiteSpace(tip) ? null : T(tip);
            ToolTipService.SetToolTip(d, string.IsNullOrWhiteSpace(resolved) ? null! : resolved);
        }
        string name = AutomationProperties.GetName(d);
        if (!string.IsNullOrEmpty(name))
            AutomationProperties.SetName(d, T(name));
    }

}
