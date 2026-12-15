using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Windows.ApplicationModel.DataTransfer;
using Windows.Foundation;

namespace Atrium.Settings;

/// <summary>One folder or file row in the File Stacks configuration lists.</summary>
public sealed partial class StackItemVm : INotifyPropertyChanged
{
    private readonly Action<StackItemVm, int> _move;
    private readonly Action<StackItemVm> _remove;

    internal StackItemVm(
        string fullPath,
        string title,
        bool showAsFile,
        Action<StackItemVm, int> move,
        Action<StackItemVm> remove)
    {
        FullPath = fullPath;
        Title = title;
        FallbackIcon = showAsFile ? Atrium.Settings.Icon.File : Atrium.Settings.Icon.Folder;
        _move = move;
        _remove = remove;
        UpName = Loc.F("Move up {0}", title);
        DownName = Loc.F("Move down {0}", title);
        RemoveName = Loc.F("Remove {0}", title);
    }

    public string FullPath { get; }
    public string Title { get; }
    public Atrium.Settings.Icon FallbackIcon { get; }
    public string UpName { get; }
    public string DownName { get; }
    public string RemoveName { get; }

    public ImageSource? Icon
    {
        get;
        set
        {
            if (ReferenceEquals(field, value)) return;
            field = value;
            PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(nameof(Icon)));
            PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(nameof(IconVisibility)));
            PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(nameof(FallbackVisibility)));
        }
    }

    public Visibility IconVisibility => Icon != null ? Visibility.Visible : Visibility.Collapsed;
    public Visibility FallbackVisibility => Icon == null ? Visibility.Visible : Visibility.Collapsed;
    public bool CanUp { get; private set => Set(ref field, value, nameof(CanUp)); }
    public bool CanDown { get; private set => Set(ref field, value, nameof(CanDown)); }

    internal void SetPosition(int index, int count)
    {
        CanUp = index > 0;
        CanDown = index < count - 1;
    }

    public void MoveUp() => _move(this, -1);
    public void MoveDown() => _move(this, 1);
    public void Remove() => _remove(this);

    public event PropertyChangedEventHandler? PropertyChanged;

    private bool Set<T>(ref T field, T value, string name)
    {
        if (EqualityComparer<T>.Default.Equals(field, value)) return false;
        field = value;
        PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(name));
        return true;
    }
}

/// <summary>Reorderable Folders or Files group card matching DockPinsPage layout.</summary>
public sealed partial class StackItemsGroup : UserControl
{
    public StackItemsGroup()
    {
        InitializeComponent();
    }

    private static StackItemsGroup? _activeDragSource;

    internal event RoutedEventHandler? AddClicked;
    internal event TypedEventHandler<ListViewBase, DragItemsCompletedEventArgs>? ItemsDragCompleted;

    private void OnAddClicked(object sender, RoutedEventArgs e) => AddClicked?.Invoke(sender, e);

    private void OnItemsDragStarting(object sender, DragItemsStartingEventArgs e) => _activeDragSource = this;

    private void OnItemsDragOver(object sender, DragEventArgs e)
    {
        if (_activeDragSource != this)
        {
            e.AcceptedOperation = DataPackageOperation.None;
            e.Handled = true;
        }
    }

    private void OnItemsDragCompleted(ListViewBase sender, DragItemsCompletedEventArgs args)
    {
        if (_activeDragSource == this) _activeDragSource = null;
        ItemsDragCompleted?.Invoke(sender, args);
    }

    private void OnLocalizeTemplate(object sender, RoutedEventArgs e)
    {
        if (sender is DependencyObject root) Loc.LocalizeTemplateControls(root);
    }
}
