using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;

namespace Atrium.Settings;

/// <summary>Application metadata, software update status, and settings file path.</summary>
public sealed partial class AboutPage : UserControl
{
    private double? _downloadProgress;
    private int _activityGen;

    public AboutPage()
    {
        InitializeComponent();
    }

    internal Image LogoImage => AboutLogo;
    internal TextBlock VersionLabel => VersionText;
    internal TextBlock PathLabel => PathText;
    internal TextBlock UpdateStatusText => UpdateStatus;
    internal ProgressRing UpdateProgressRing => UpdateProgress;
    internal Button CheckButton => CheckUpdateButton;
    internal StackPanel ReleaseLinksPanel => ReleaseLinks;
    internal Button InstallButton => InstallRelease;
    internal HyperlinkButton ReleaseNotesLink => ReleaseNotes;
    internal ToggleTile AutoUpdateToggle => AutoUpdateSwitch;

    internal event RoutedEventHandler? CheckForUpdatesClicked;
    internal event RoutedEventHandler? InstallReleaseClicked;
    internal event RoutedEventHandler? AutoUpdateToggled;

    internal void Load(BarSettings s) => AutoUpdateSwitch.IsOn = s.AutoUpdate;

    // CONTROLS.md Activity: fade in after 150 ms so fast checks never flicker.
    internal async void SetActivity(bool active)
    {
        int gen = ++_activityGen;
        if (!active)
        {
            UpdateProgress.Opacity = 0;
            UpdateProgress.IsActive = false;
            UpdateProgress.Visibility = Visibility.Collapsed;
            return;
        }
        await Task.Delay((int)Design.ControlActivityDelay);
        if (gen != _activityGen) return;
        UpdateProgress.Visibility = Visibility.Visible;
        UpdateProgress.IsActive = true;
        UpdateProgress.Opacity = 1;
    }

    internal void SetDownloadProgress(double? progress)
    {
        _downloadProgress = progress is double p ? Math.Clamp(p, 0, 1) : null;
        DownloadProgressBar.Visibility = _downloadProgress.HasValue ? Visibility.Visible : Visibility.Collapsed;
        SyncDownloadProgress();
    }

    private void SyncDownloadProgress()
    {
        if (!_downloadProgress.HasValue || DownloadProgressBar.ActualWidth <= 0) return;
        DownloadProgressFill.Width = Math.Max(4, DownloadProgressBar.ActualWidth * _downloadProgress.Value);
    }

    private void OnDownloadProgressSizeChanged(object sender, SizeChangedEventArgs e) => SyncDownloadProgress();
    private void OnCheckForUpdates(object sender, RoutedEventArgs e) => CheckForUpdatesClicked?.Invoke(sender, e);
    private void OnInstallRelease(object sender, RoutedEventArgs e) => InstallReleaseClicked?.Invoke(sender, e);
    private void OnAutoUpdateToggled(object sender, RoutedEventArgs e) => AutoUpdateToggled?.Invoke(sender, e);
}
