// Minimal UI objects isolate Loc.cs's traversal without opening an application.
using System.Runtime.CompilerServices;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls.Primitives;

namespace Microsoft.UI.Xaml
{
    public class DependencyObject { }
    public class UIElement : DependencyObject { }
    public class FrameworkElement : UIElement
    {
        public string Name { get; set; } = "";
        public FlyoutBase? ContextFlyout { get; set; }
        public object? Tag { get; set; }
    }
}
namespace Microsoft.UI.Xaml.Documents
{
    public class Inline : DependencyObject { }
    public class InlineCollection : List<Inline> { }
    public class Run : Inline { public string Text { get; set; } = ""; }
    public class Span : Inline { public InlineCollection Inlines { get; } = []; }
}
namespace Microsoft.UI.Xaml.Controls.Primitives
{
    public class FlyoutBase : DependencyObject { }
}
namespace Microsoft.UI.Xaml.Controls
{
    public class TextBlock : FrameworkElement { public string Text { get; set; } = ""; public Documents.InlineCollection Inlines { get; } = []; }
    public class Panel : FrameworkElement { public List<UIElement> Children { get; } = []; }
    public class Border : FrameworkElement { public UIElement? Child { get; set; } }
    public class ContentPresenter : FrameworkElement { public object? Content { get; set; } }
    public class ContentControl : FrameworkElement { public object? Content { get; set; } }
    public class UserControl : FrameworkElement { public UIElement? Content { get; set; } }
    public class Button : ContentControl { public FlyoutBase? Flyout { get; set; } }
    public class ComboBoxItem : ContentControl { }
    public class ToggleSwitch : FrameworkElement
    {
        public object? Header { get; set; }
        public object? OnContent { get; set; }
        public object? OffContent { get; set; }
    }
    public class ComboBox : FrameworkElement
    {
        public int SelectedIndex { get; set; } = -1;
        public object? Header { get; set; }
        public string PlaceholderText { get; set; } = "";
        public List<object> Items { get; } = [];
    }
    public class TextBox : FrameworkElement { public object? Header { get; set; } public string PlaceholderText { get; set; } = ""; }
    public class Flyout : FlyoutBase { public UIElement? Content { get; set; } }
    public class MenuFlyoutItemBase : DependencyObject { }
    public class MenuFlyout : FlyoutBase { public List<MenuFlyoutItemBase> Items { get; } = []; }
    public class MenuFlyoutItem : MenuFlyoutItemBase { public string Text { get; set; } = ""; }
    public class MenuFlyoutSubItem : MenuFlyoutItemBase { public string Text { get; set; } = ""; public List<MenuFlyoutItemBase> Items { get; } = []; }
    public static class ToolTipService
    {
        private sealed class Holder { public object? Value; }
        private static readonly ConditionalWeakTable<DependencyObject, Holder> Tips = [];
        public static object? GetToolTip(DependencyObject d) => Tips.TryGetValue(d, out var h) ? h.Value : null;
        public static void SetToolTip(DependencyObject d, object? o) => Tips.GetOrCreateValue(d).Value = o;
    }
}
namespace Microsoft.UI.Xaml.Media
{
    public static class VisualTreeHelper
    {
        private static readonly ConditionalWeakTable<DependencyObject, DependencyObject[]> Tree = [];
        internal static void SetVisualChildren(DependencyObject parent, params DependencyObject[] children) => Tree.AddOrUpdate(parent, children);
        public static int GetChildrenCount(DependencyObject d) => Tree.TryGetValue(d, out var list) ? list.Length : 0;
        public static DependencyObject GetChild(DependencyObject d, int i) => Tree.TryGetValue(d, out var list) ? list[i] : throw new NotSupportedException();
    }
}
namespace Microsoft.UI.Xaml.Automation
{
    public static class AutomationProperties
    {
        private sealed class Holder { public string Value = ""; }
        private static readonly ConditionalWeakTable<DependencyObject, Holder> Names = [];
        public static string GetName(DependencyObject d) => Names.TryGetValue(d, out var h) ? h.Value : "";
        public static void SetName(DependencyObject d, string s) => Names.GetOrCreateValue(d).Value = s;
    }
}
namespace Atrium.Settings
{
    public static class CoreClient { public static string SettingsPath => "unused-review-fixture.json"; }
    public class ToggleTile : Microsoft.UI.Xaml.Controls.UserControl
    {
        public string Title { get; set; } = "";
        public string Note { get; set; } = "";
        public string SwitchName { get; set; } = "";
    }
    public class NavLabel : DependencyObject { public string Text { get; set; } = ""; }
}
