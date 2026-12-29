// Copyright (C) 2026 The Boxedwine Team
// SPDX-License-Identifier: GPL-2.0-or-later
using System.Windows;
using System.Windows.Automation;
using System.Windows.Automation.Peers;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Threading;
using Boxedwine.Library;
using Microsoft.Win32;

namespace Boxedwine.UI;

internal sealed class FormWindow : Window
{
    private readonly DockPanel dock = new() { Margin = new Thickness(24) };
    private readonly ScrollViewer scroll = new() { VerticalScrollBarVisibility = ScrollBarVisibility.Auto, HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled };
    public StackPanel Body { get; } = new() { Margin = new Thickness(0, 0, 12, 0) };
    public StackPanel Buttons { get; } = new() { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right };
    public FormWindow(Window owner, string title, string? explanation = null, double width = 560, double height = 0)
    {
        ThemeMode = Application.Current.ThemeMode;
        SetResourceReference(StyleProperty, typeof(Window));
        SetResourceReference(BackgroundProperty, "PageBrush");
        SetResourceReference(ForegroundProperty, "TextBrush");
        Owner = owner; Title = title; Width = width; MinWidth = width; MaxHeight = Math.Max(480, SystemParameters.WorkArea.Height - 70);
        WindowStartupLocation = WindowStartupLocation.CenterOwner; ShowInTaskbar = false;
        if (height > 0) Height = Math.Min(height, MaxHeight); else SizeToContent = SizeToContent.Height;
        dock.SetResourceReference(Panel.BackgroundProperty, "PageBrush");
        var heading = new TextBlock { Text = title, FontSize = 25, FontWeight = FontWeights.SemiBold, Margin = new Thickness(0, 0, 0, 18), TextWrapping = TextWrapping.Wrap };
        DockPanel.SetDock(heading, Dock.Top); dock.Children.Add(heading);
        Buttons.Margin = new Thickness(0, 22, 0, 0); DockPanel.SetDock(Buttons, Dock.Bottom); dock.Children.Add(Buttons);
        scroll.Content = Body;
        dock.Children.Add(scroll); Content = dock;
        if (explanation != null) Body.Children.Add(Paragraph(explanation));
        PreviewKeyDown += (_, e) => { if (e.Key == Key.Escape) { DialogResult = false; e.Handled = true; } };
    }
    public void UseTabs(params (string Title, StackPanel Content)[] pages)
    {
        scroll.Content = null;
        dock.Children.Remove(scroll);
        var tabs = new TabControl { BorderThickness = new Thickness(0), Padding = new Thickness(0, 16, 0, 0) };
        tabs.SetResourceReference(BackgroundProperty, "PageBrush");
        tabs.SetResourceReference(ForegroundProperty, "TextBrush");
        foreach (var page in pages)
        {
            var viewport = new ScrollViewer { Content = page.Content, VerticalScrollBarVisibility = ScrollBarVisibility.Auto, HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled };
            tabs.Items.Add(new TabItem { Header = page.Title, Content = viewport, Padding = new Thickness(14, 8, 14, 8) });
        }
        dock.Children.Add(tabs);
    }
    public static TextBlock Paragraph(string text) => new() { Text = text, Style = (Style)Application.Current.FindResource("Body") };
    public static TextBox SelectableParagraph(string text) => new() { Text = text, Style = (Style)Application.Current.FindResource("SelectableBody") };
    public static TextBlock Heading(string text) => new() { Text = text, FontSize = 17, FontWeight = FontWeights.SemiBold, Margin = new Thickness(0, 16, 0, 10), TextWrapping = TextWrapping.Wrap };
    public Button Button(string title, Action action, bool primary = false)
    {
        var button = new Button { Content = title, MinWidth = 85, Padding = new Thickness(14, 8, 14, 8), Margin = new Thickness(8, 0, 0, 0), IsDefault = primary };
        button.Click += (_, _) => { try { action(); } catch (Exception error) { Dialogs.Error(this, error.Message); } }; Buttons.Children.Add(button); return button;
    }
    public void Cancel() => Button("Cancel", () => DialogResult = false);
    public void Field(string label, FrameworkElement control, string? description = null)
    {
        Body.Children.Add(new Label { Content = label, Target = control, Padding = new Thickness(0, 0, 0, 6), FontWeight = FontWeights.SemiBold });
        control.Margin = new Thickness(0, 0, 0, 16); AutomationProperties.SetName(control, label); Body.Children.Add(control);
        if (description != null) Body.Children.Add(Paragraph(description));
    }
    public static TextBox Text(string value, bool multiline = false) => new() { Text = value, Padding = new Thickness(9, 7, 9, 7), AcceptsReturn = multiline, TextWrapping = multiline ? TextWrapping.Wrap : TextWrapping.NoWrap, Height = multiline ? 92 : double.NaN, VerticalScrollBarVisibility = multiline ? ScrollBarVisibility.Auto : ScrollBarVisibility.Hidden };
    public static ComboBox Choices(Dictionary<string, string> options, string selected)
    {
        var box = new ComboBox { ItemsSource = options, DisplayMemberPath = "Value", SelectedValuePath = "Key", SelectedValue = selected, HorizontalAlignment = HorizontalAlignment.Stretch, MinHeight = 34 };
        return box;
    }
}

internal static class Dialogs
{
    public static void Error(Window owner, string message) => Info(owner, "Something needs attention", message);
    public static void Info(Window owner, string title, string message)
    {
        var form = new FormWindow(owner, title, message); form.Button("Close", () => form.DialogResult = true, true); form.ShowDialog();
    }
    public static bool Confirm(Window owner, string title, string message, string action)
    {
        var form = new FormWindow(owner, title, message); form.Cancel(); form.Button(action, () => form.DialogResult = true, true); return form.ShowDialog() == true;
    }
    public static string? Folder(Window owner, string title, string? initial = null)
    {
        var picker = new OpenFolderDialog { Title = title, Multiselect = false };
        if (initial != null) picker.InitialDirectory = initial;
        return picker.ShowDialog(owner) == true ? picker.FolderName : null;
    }
    public static string? File(Window owner, string title, string filter, string? initial = null)
    {
        var picker = new OpenFileDialog { Title = title, Filter = filter, CheckFileExists = true };
        if (initial != null) picker.InitialDirectory = initial;
        return picker.ShowDialog(owner) == true ? picker.FileName : null;
    }
    private static void Choice(FormWindow form, string title, string description, Action selected)
    {
        var panel = new StackPanel(); panel.Children.Add(new TextBlock { Text = title, FontWeight = FontWeights.SemiBold });
        panel.Children.Add(new TextBlock { Text = description, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 5, 0, 0) });
        var button = new Button { Content = panel, HorizontalContentAlignment = HorizontalAlignment.Left, Padding = new Thickness(14), Margin = new Thickness(0, 0, 0, 10) };
        button.Click += (_, _) => { try { selected(); } catch (Exception error) { Error(form, error.Message); } }; form.Body.Children.Add(button);
    }
    public static string? AddPurpose(Window owner)
    {
        var form = new FormWindow(owner, "Add to Library", "What would you like to add?"); string? result = null;
        void Select(string purpose) { result = purpose; form.DialogResult = true; }
        Choice(form, "App or installer", "Install an app or add one that is ready to run.", () => Select("app"));
        Choice(form, "Collection", "Add a folder of games and apps to browse and install later.", () => Select("collection"));
        Choice(form, "Restore a backup", "Restore saved app files and settings.", () => Select("backup"));
        form.Cancel(); form.ShowDialog(); return result;
    }
    public sealed record SourceRequest(PreparedAppSource? Prepared, bool Remote, bool Back = false);
    public static SourceRequest? AddSource(Window owner, bool collection)
    {
        var form = new FormWindow(owner, collection ? "Add Collection" : "Add App or Installer", collection
            ? "A collection is a list of apps you can browse; apps are downloaded only when you choose to install them. To add the extended Boxedwine demo collection, enter https://boxedwine.org/demos.json below."
            : "Choose where your files are."); SourceRequest? result = null;
        CancellationTokenSource? cancellation = null;
        bool closed = false, closeAfterCancellation = false;
        var error = new TextBlock { TextWrapping = TextWrapping.Wrap, FontWeight = FontWeights.SemiBold, Visibility = Visibility.Collapsed };
        AutomationProperties.SetAutomationId(error, "add-source-error");
        AutomationProperties.SetLiveSetting(error, AutomationLiveSetting.Assertive);
        var status = FormWindow.Paragraph(""); status.Visibility = Visibility.Collapsed;
        var progress = new ProgressBar { Height = 5, Margin = new Thickness(0, 0, 0, 12), Visibility = Visibility.Collapsed };
        Control[] inputs = [];
        Button? download = null, back = null, cancel = null;
        void ShowError(string message)
        {
            error.Text = message.Length == 0 ? "" : "Could not use this source: " + message;
            error.Visibility = message.Length == 0 ? Visibility.Collapsed : Visibility.Visible;
            if (message.Length > 0)
            {
                error.BringIntoView();
                UIElementAutomationPeer.FromElement(error)?.RaiseAutomationEvent(AutomationEvents.LiveRegionChanged);
            }
        }
        void CancelDownload()
        {
            cancellation?.Cancel(); cancel!.IsEnabled = false; status.Text = "Cancelling and cleaning up…";
        }
        async Task Prepare(string source, bool remote)
        {
            if (cancellation != null || closed) return;
            ShowError("");
            using var attempt = new CancellationTokenSource(); cancellation = attempt;
            foreach (var input in inputs) input.IsEnabled = false;
            download!.IsEnabled = back!.IsEnabled = false; cancel!.Content = remote ? "Cancel Download" : "Cancel";
            status.Text = "Checking source…"; status.Visibility = progress.Visibility = Visibility.Visible; progress.IsIndeterminate = true;
            PreparedAppSource? prepared = null;
            try
            {
                var updates = new Progress<OperationProgress>(value =>
                {
                    if (closed || cancellation != attempt || attempt.IsCancellationRequested) return;
                    status.Text = value.Message; progress.IsIndeterminate = value.Total <= 0; progress.Value = value.Percent;
                });
                prepared = await Task.Run(() => PreparedAppSource.Prepare(source, remote, collection, attempt.Token, updates));
                attempt.Token.ThrowIfCancellationRequested();
            }
            catch (OperationCanceledException) when (attempt.IsCancellationRequested) { prepared?.Dispose(); prepared = null; }
            catch (Exception failure)
            {
                prepared?.Dispose(); prepared = null;
                if (!closed && !closeAfterCancellation) ShowError(failure is OperationCanceledException ? "The download timed out. Check the link and try again." : failure.Message);
            }
            finally
            {
                cancellation = null;
                if (!closed)
                {
                    foreach (var input in inputs) input.IsEnabled = true;
                    download.IsEnabled = back.IsEnabled = cancel.IsEnabled = true; cancel.Content = "Cancel";
                    status.Visibility = progress.Visibility = Visibility.Collapsed;
                }
            }
            if (closed || closeAfterCancellation) { prepared?.Dispose(); if (!closed) form.Close(); }
            else if (prepared != null) { result = new(prepared, remote); form.DialogResult = true; }
        }
        void Pick(bool folder)
        {
            string? source = folder ? Folder(form, "Choose Folder") : File(form, "Choose File", collection ? "Boxedwine collection|*.json" : "App files and disc images|*.zip;*.exe;*.msi;*.iso;*.cue;*.json");
            if (source != null) _ = Prepare(source, false);
        }
        Choice(form, "Choose file…", collection ? "Collection JSON" : "ZIP, EXE, MSI, ISO, or CUE", () => Pick(false));
        if (!collection) Choice(form, "Choose folder…", "An app or setup with supporting files.", () => Pick(true));
        var link = FormWindow.Text(""); form.Field("File download URL", link);
        inputs = form.Body.Children.OfType<Control>().ToArray();
        form.Body.Children.Add(error); form.Body.Children.Add(status); form.Body.Children.Add(progress);
        link.TextChanged += (_, _) => ShowError("");
        download = form.Button("Download & Continue", () =>
        {
            if (!Uri.TryCreate(link.Text.Trim(), UriKind.Absolute, out var uri) || !PreparedAppSource.ValidUrl(uri)) { ShowError("Enter a complete HTTP or HTTPS file link."); link.Focus(); return; }
            _ = Prepare(uri.AbsoluteUri, true);
        }, true);
        back = form.Button("Back", () => { result = new(null, false, true); form.DialogResult = true; });
        cancel = form.Button("Cancel", () => { if (cancellation != null) CancelDownload(); else form.DialogResult = false; });
        form.Closing += (_, e) =>
        {
            if (cancellation == null) return;
            e.Cancel = true; closeAfterCancellation = true; CancelDownload();
        };
        form.Closed += (_, _) => { closed = true; cancellation?.Cancel(); };
        form.ShowDialog(); return result;
    }
    public sealed record AddRequest(string Kind, string Program, string Name, string Windows, CatalogWine Wine, bool BrowseDisc = false);
    private static AddRequest? ReviewDisc(Window owner, PreparedAppSource source, IReadOnlyList<CatalogWine> wines, WineReference? current)
    {
        var form = new FormWindow(owner, "Install from disc", "The first disc is mounted automatically. Install starts its autorun program, or opens the disc in Wine Explorer if none is available.", 620);
        var name = FormWindow.Text(source.Name); form.Field("App name", name);
        var discs = new CdromImagesEditor(form, source.DiscImages!);
        form.Body.Children.Add(FormWindow.Heading("CD-ROM images")); form.Body.Children.Add(discs);
        form.Body.Children.Add(FormWindow.Paragraph("Images stay in their current location. Keep CUE sheets and their track files together."));
        var options = new StackPanel(); form.Body.Children.Add(new Expander { Header = "Compatibility options", Content = options });
        var wine = new ComboBox { ItemsSource = wines, SelectedItem = wines.FirstOrDefault(w => w.Sha256 == current?.Sha256) ?? wines.FirstOrDefault(), MinHeight = 34 };
        if (wines.Count > 1) { options.Children.Add(new Label { Content = "Wine version", Target = wine }); options.Children.Add(wine); }
        var windows = FormWindow.Choices(LaunchArguments.WindowsVersions, "wineDefault"); options.Children.Add(new Label { Content = "Windows version", Target = windows }); options.Children.Add(windows);
        AddRequest? result = null;
        void Select(bool browse)
        {
            if (name.Text.Trim().Length == 0) throw new InvalidOperationException("Enter an app name.");
            var images = CdromImages.PrepareImport(discs.Images);
            if (wine.SelectedItem is not CatalogWine selected) throw new InvalidOperationException("The release Wine list is unavailable.");
            source.DiscImages!.Clear(); source.DiscImages.AddRange(images);
            result = new("disc", "", name.Text.Trim(), (string)windows.SelectedValue, selected, browse); form.DialogResult = true;
        }
        form.Cancel(); form.Button("Browse disc", () => Select(true)); form.Button("Install", () => Select(false), true);
        WindowSizing.FitHeightOnOpen(form);
        form.ShowDialog(); return result;
    }
    public static AddRequest? ReviewApp(Window owner, PreparedAppSource source, IReadOnlyList<CatalogWine> wines, WineReference? current)
    {
        if (source.DiscImages != null) return ReviewDisc(owner, source, wines, current);
        var form = new FormWindow(owner, "Review App", source.Original, 620);
        var name = FormWindow.Text(source.Name); form.Field("App name", name);
        var action = FormWindow.Choices(new() { [""] = "Choose how to add these files", ["app"] = "Ready-to-run app", ["installer"] = "Run an installer" }, source.SuggestedAction); form.Field("Add as", action);
        var programs = new ComboBox { MinHeight = 34 }; form.Field("Program", programs);
        var folderHint = FormWindow.Paragraph("For a ready-to-run app, choose its containing folder so supporting files are included."); form.Body.Children.Add(folderHint);
        var storage = FormWindow.Paragraph(""); form.Body.Children.Add(storage);
        var options = new StackPanel(); form.Body.Children.Add(new Expander { Header = "Compatibility options", Content = options });
        var wine = new ComboBox { ItemsSource = wines, SelectedItem = wines.FirstOrDefault(w => w.Sha256 == current?.Sha256) ?? wines.FirstOrDefault(), MinHeight = 34 };
        if (wines.Count > 1) { options.Children.Add(new Label { Content = "Wine version", Target = wine }); options.Children.Add(wine); }
        var windows = FormWindow.Choices(LaunchArguments.WindowsVersions, "wineDefault"); options.Children.Add(new Label { Content = "Windows version", Target = windows }); options.Children.Add(windows);
        AddRequest? result = null;
        form.Cancel(); var add = form.Button("Add App", () =>
        {
            if (action.SelectedValue is not string kind || kind.Length == 0 || programs.SelectedItem is not string program || name.Text.Trim().Length == 0) throw new InvalidOperationException("Choose an action and program, and enter an app name.");
            if (kind == "app" && !source.IsDirectory) throw new InvalidOperationException("Go back and choose the app’s containing folder.");
            if (wine.SelectedItem is not CatalogWine selected) throw new InvalidOperationException("The release Wine list is unavailable.");
            result = new(kind == "app" ? "folder" : source.IsDirectory ? "installerFolder" : "installer", program, name.Text.Trim(), (string)windows.SelectedValue, selected); form.DialogResult = true;
        }, true);
        form.Button("Back", () => { result = new("back", "", "", "", wines.FirstOrDefault()!); form.DialogResult = true; });
        void Changed()
        {
            string kind = (string)action.SelectedValue;
            var candidates = source.Programs.Where(p => kind != "app" || p.EndsWith(".exe", StringComparison.OrdinalIgnoreCase)).ToList(); programs.ItemsSource = candidates;
            var preferred = candidates.Where(p => kind == "app" ? !new ProgramCandidate(p).IsMaintenance : p.EndsWith(".msi", StringComparison.OrdinalIgnoreCase) || System.Text.RegularExpressions.Regex.IsMatch(Path.GetFileName(p), "^(setup|install)", System.Text.RegularExpressions.RegexOptions.IgnoreCase)).ToList();
            programs.SelectedItem = preferred.Count == 1 ? preferred[0] : candidates.Count == 1 ? candidates[0] : null;
            add.Content = kind == "installer" ? "Run Installer" : "Add App";
            folderHint.Visibility = kind == "app" && !source.IsDirectory ? Visibility.Visible : Visibility.Collapsed;
            storage.Text = kind == "installer" && !source.RequiresCopy
                ? "Boxedwine mounts this installer folder without copying its files:\n" + (source.IsDirectory ? source.Source : Path.GetDirectoryName(Path.GetFullPath(source.Source))) + "\nKeep it available to run setup again. Backups include the installed app, but not these source files."
                : "Boxedwine copies these files into your library. Your original files stay in place.";
        }
        action.SelectionChanged += (_, _) => Changed(); Changed(); form.ShowDialog(); return result;
    }
    public static string? ReviewCollection(Window owner, CollectionSnapshot snapshot, CollectionStore store)
    {
        var form = new FormWindow(owner, "Review Collection", "Apps download when you choose to install them. Installed copies and saves are kept.", 620);
        var destination = new ComboBox { IsEditable = true, Text = snapshot.Folder, ItemsSource = new[] { "Demos" }.Concat(store.Load().Folders.Select(f => f.Name)).Distinct().ToList(), MinHeight = 34 };
        form.Field("Folder name", destination);
        var summary = FormWindow.Paragraph(""); form.Body.Children.Add(summary);
        void Changed() { try { summary.Text = store.Preview(snapshot, destination.Text).ToString() + ". Listings absent from this import are kept."; } catch (Exception error) { summary.Text = error.Message; } }
        destination.AddHandler(TextBox.TextChangedEvent, new TextChangedEventHandler((_, _) => Changed())); Changed();
        form.Body.Children.Add(FormWindow.Paragraph(string.Join(", ", snapshot.Apps.Take(8).Select(a => a["Name"]))));
        string? result = null; form.Cancel(); form.Button("Add Collection", () => { result = CollectionSnapshot.FolderName(destination.Text); form.DialogResult = true; }, true);
        form.Button("Back", () => { result = ""; form.DialogResult = true; }); form.ShowDialog(); return result;
    }
    public static CatalogWine? Wine(Window owner, string title, IReadOnlyList<CatalogWine> wines, WineReference? current = null)
    {
        if (wines.Count == 1) return wines[0];
        if (wines.Count == 0) { Error(owner, "The release Wine list is unavailable."); return null; }
        var form = new FormWindow(owner, title, "Wine packages are checked against the release catalog. Identical packages share storage.");
        var choice = new ListBox { ItemsSource = wines, SelectedItem = wines.FirstOrDefault(w => w.Sha256 == current?.Sha256) ?? wines.FirstOrDefault(), MaxHeight = 340 };
        form.Field("Wine version", choice); form.Cancel(); form.Button("Use Wine", () => form.DialogResult = true, true);
        return form.ShowDialog() == true ? choice.SelectedItem as CatalogWine : null;
    }
    public sealed record ProgramChoice(string? Path, string? External, WineTool? Tool = null);
    public static ProgramChoice? Program(Window owner, LibraryRepository repository, LibraryApp app, bool external = false)
    {
        var form = new FormWindow(owner, external ? "Run another program" : "Choose the program to open", external ? "Use this app's Windows files and settings. Your usual program stays selected." : "Select the app itself rather than its setup program or uninstaller.", 650, 650);
        var programs = repository.Programs(app); var search = FormWindow.Text(""); form.Field("Search programs", search);
        var list = new ListBox { ItemsSource = programs, MaxHeight = external ? 160 : 290, SelectedItem = external ? null : programs.FirstOrDefault(p => p.Path == app.Executable) ?? programs.FirstOrDefault() };
        ListBox? tools = null;
        if (external)
        {
            tools = new ListBox { MaxHeight = 240, HorizontalContentAlignment = HorizontalAlignment.Stretch };
            ScrollViewer.SetHorizontalScrollBarVisibility(tools, ScrollBarVisibility.Disabled);
            foreach (var tool in WineTools.All)
            {
                var text = new StackPanel { Margin = new Thickness(4) };
                text.Children.Add(new TextBlock { Text = tool.Name, FontWeight = FontWeights.SemiBold });
                text.Children.Add(new TextBlock { Text = tool.Description, TextWrapping = TextWrapping.Wrap });
                var item = new ListBoxItem { Content = text, Tag = tool, HorizontalContentAlignment = HorizontalAlignment.Stretch };
                AutomationProperties.SetName(item, tool.Name + ". " + tool.Description);
                tools.Items.Add(item);
            }
            form.Field("Wine Tools", tools, "Use this app’s Windows environment and registry.");
            tools.SelectionChanged += (_, _) => { if (tools.SelectedItem != null) list.SelectedItem = null; };
            list.SelectionChanged += (_, _) => { if (list.SelectedItem != null) tools.SelectedItem = null; };
        }
        form.Field(external ? "Installed Programs" : "Programs", list);
        search.TextChanged += (_, _) =>
        {
            list.ItemsSource = programs.Where(p => p.WindowsPath.Contains(search.Text, StringComparison.CurrentCultureIgnoreCase)).ToList();
            if (tools != null) foreach (ListBoxItem item in tools.Items)
            {
                bool matches = ((WineToolInfo)item.Tag).Matches(search.Text);
                if (!matches && item.IsSelected) item.IsSelected = false;
                item.Visibility = matches ? Visibility.Visible : Visibility.Collapsed;
            }
        };
        ProgramChoice? result = null;
        void Choose()
        {
            if (tools?.SelectedItem is ListBoxItem { Tag: WineToolInfo tool }) result = new(null, null, tool.Tool);
            else if (list.SelectedItem is ProgramCandidate selected) result = new(selected.Path, null);
            else return;
            form.DialogResult = true;
        }
        if (external) form.Button("Choose File…", () =>
        {
            string? path = File(form, "Choose a program or installer", "Windows programs|*.exe;*.msi");
            if (path == null) return;
            if (!Confirm(form, "Run a file from this PC?", "The program can use and modify files in its containing folder:\n\n" + Path.GetDirectoryName(path), "Run")) return;
            result = new(null, path); form.DialogResult = true;
        });
        form.Cancel(); var run = form.Button(external ? "Run" : "Use This Program", Choose, true);
        void UpdateRun() => run.IsEnabled = list.SelectedItem != null || tools?.SelectedItem != null;
        list.SelectionChanged += (_, _) => UpdateRun();
        if (tools != null) { tools.SelectionChanged += (_, _) => UpdateRun(); tools.MouseDoubleClick += (_, _) => Choose(); }
        UpdateRun();
        list.MouseDoubleClick += (_, _) => Choose();
        form.ShowDialog(); return result;
    }
    public sealed record AppEdit(LibraryApp App, CatalogWine? Update, bool RollBack);

    public static AppEdit? Edit(Window owner, LibraryRepository repository, LibraryApp original, CatalogWine? update, System.Runtime.InteropServices.Architecture architecture, Func<LibraryApp, ImageSource?> resolveIcon)
    {
        var app = DataFormat.Clone(original); var form = new FormWindow(owner, "App settings", null, 620);
        var iconEditor = new AppIconEditor(form, app, resolveIcon);
        var name = FormWindow.Text(app.Name); form.Field("Name", name);
        var program = new Button { Content = app.Executable == null ? "Choose Program…" : new ProgramCandidate(app.Executable).WindowsPath, HorizontalContentAlignment = HorizontalAlignment.Left, Padding = new Thickness(10, 7, 10, 7), Margin = new Thickness(0, 0, 0, 16) };
        if (app.BuiltIn == null)
        {
            program.Click += (_, _) => { var choice = Program(form, repository, app); if (choice?.Path != null) { app.Executable = choice.Path; program.Content = new ProgramCandidate(choice.Path).WindowsPath; iconEditor.Refresh(); } };
            form.Field("Program", program);
        }
        var resolution = new ComboBox { IsEditable = true, ItemsSource = new[] { "640x480", "800x600", "1024x768", "1280x720", "1920x1080" }, Text = app.Resolution, Width = 160, MinHeight = 34 };
        AutomationProperties.SetName(resolution, "Window size");
        form.Body.Children.Add(new Label { Content = "Window size", Target = resolution, Padding = new Thickness(0, 0, 0, 6), FontWeight = FontWeights.SemiBold });
        var full = new CheckBox { Content = "Open in full screen", IsChecked = app.FullScreen, Margin = new Thickness(20, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center };
        var displayRow = new WrapPanel { Margin = new Thickness(0, 0, 0, 16) };
        displayRow.Children.Add(resolution); displayRow.Children.Add(full); form.Body.Children.Add(displayRow);
        int mousePercent = LaunchArguments.MouseSensitivity(app.BoxedwineArguments ?? []);
        var mouse = new Slider { Minimum = Math.Min(25, mousePercent), Maximum = Math.Max(400, mousePercent), Value = mousePercent, TickFrequency = 1, IsSnapToTickEnabled = true, SmallChange = 1, LargeChange = 10, VerticalAlignment = VerticalAlignment.Center };
        AutomationProperties.SetName(mouse, "Mouse sensitivity");
        var mouseValue = new TextBlock { Text = mousePercent + "%", MinWidth = 52, Margin = new Thickness(12, 0, 8, 0), VerticalAlignment = VerticalAlignment.Center };
        var mouseReset = new Button { Content = "Reset", Padding = new Thickness(10, 4, 10, 4) };
        AutomationProperties.SetName(mouseReset, "Reset mouse sensitivity");
        var mouseRow = new DockPanel(); DockPanel.SetDock(mouseReset, Dock.Right); mouseRow.Children.Add(mouseReset); DockPanel.SetDock(mouseValue, Dock.Right); mouseRow.Children.Add(mouseValue); mouseRow.Children.Add(mouse);
        const string mouseHelp = "Adjusts mouse movement while a game captures the cursor. Applies the next time you launch the app.";
        mouse.ToolTip = mouseHelp;
        AutomationProperties.SetHelpText(mouse, mouseHelp);
        var mouseHeading = new DockPanel { Margin = new Thickness(0, 0, 0, 6) };
        mouseHeading.Children.Add(new Label { Content = "Mouse sensitivity", Target = mouse, Padding = new Thickness(0), FontWeight = FontWeights.SemiBold, VerticalAlignment = VerticalAlignment.Center });
        var mouseHint = new TextBlock { Text = "100% is normal · Captured mouse only", FontSize = 12, Margin = new Thickness(12, 0, 0, 0), TextWrapping = TextWrapping.Wrap, VerticalAlignment = VerticalAlignment.Center, ToolTip = mouseHelp };
        mouseHint.SetResourceReference(TextBlock.ForegroundProperty, "MutedBrush"); mouseHeading.Children.Add(mouseHint);
        form.Body.Children.Add(mouseHeading);
        mouseRow.Margin = new Thickness(0, 0, 0, 16); form.Body.Children.Add(mouseRow);
        var windows = FormWindow.Choices(LaunchArguments.WindowsVersions, app.PreferredWindows); form.Field("Windows version", windows);
        windows.Margin = new Thickness(0, 0, 0, 6);
        var windowsHelp = FormWindow.Paragraph("Applies on the next launch.");
        windowsHelp.Margin = new Thickness(0); form.Body.Children.Add(windowsHelp);
        var cdromHeading = FormWindow.Heading("CD-ROM images");
        cdromHeading.Margin = new Thickness(0, 24, 0, 8); form.Body.Children.Add(cdromHeading);
        var discs = new CdromImagesEditor(form, app.CdromImages ?? []);
        form.Body.Children.Add(discs);
        var advanced = new StackPanel { Margin = new Thickness(0, 0, 12, 0) };
        var summary = app.WinePackage is { } current
            ? $"Wine {current.WineVersion} · Filesystem {current.FilesystemVersion} · saved for this app"
            : "Wine " + (app.SavedWineVersion ?? repository.DefaultWine?.WineVersion ?? "not configured") +
                (app.SavedWineVersion != null ? " · saved for this app" : " · library default");
        advanced.Children.Add(FormWindow.Paragraph(summary));
        form.UseTabs(("General", form.Body), ("Advanced", advanced));
        TextBlock? Field(string label, FrameworkElement control, string? description = null, string? hint = null, Button? action = null)
        {
            var field = new StackPanel { Margin = new Thickness(0, 0, 0, 16) };
            var heading = new DockPanel { Margin = new Thickness(0, 0, 0, 6) };
            if (action != null) { DockPanel.SetDock(action, Dock.Right); heading.Children.Add(action); }
            heading.Children.Add(new Label { Content = label, Target = control, Padding = new Thickness(0), FontWeight = FontWeights.SemiBold, VerticalAlignment = VerticalAlignment.Center });
            if (hint != null)
            {
                var instructions = new TextBlock { Text = hint, FontSize = 12, Margin = new Thickness(12, 0, 0, 0), TextWrapping = TextWrapping.Wrap, VerticalAlignment = VerticalAlignment.Center };
                instructions.SetResourceReference(TextBlock.ForegroundProperty, "MutedBrush"); heading.Children.Add(instructions);
            }
            field.Children.Add(heading); field.Children.Add(control); advanced.Children.Add(field);
            AutomationProperties.SetName(control, label);
            AutomationProperties.SetHelpText(control, string.Join(" ", new[] { hint, description }.Where(s => s != null)));
            if (description == null) return null;
            var help = FormWindow.Paragraph(description); help.Margin = new Thickness(0, 6, 0, 0); field.Children.Add(help); return help;
        }
        var options = new Dictionary<string, string> { ["keep"] = "Keep current filesystem" };
        if (update != null)
        {
            string size = System.IO.File.Exists(repository.PackagePath(update.Reference)) ? "" : $" ({update.Bytes / 1048576.0:0} MB download)";
            options["update"] = $"Update to filesystem {update.FilesystemVersion}{size}";
        }
        if (app.PreviousWinePackage is { } previous)
            options["rollback"] = $"Roll back to filesystem {previous.FilesystemVersion}";
        ComboBox? support = null;
        if (options.Count > 1)
        {
            support = FormWindow.Choices(options, "keep");
            AutomationProperties.SetName(support, "Windows support");
            Field("Windows support", support, "Save to switch this app only. Updates keep one previous filesystem. Rolling back leaves your game files and saves as they are.");
        }
        Field("App icon", iconEditor);
        var renderer = FormWindow.Choices(new() { ["wineDefault"] = "Use Wine's default", ["openGL"] = "OpenGL", ["gdi"] = "GDI (compatibility)" }, app.PreferredRenderer);
        Field("Wine renderer", renderer, "GDI supports older 2D apps; disables Direct3D acceleration.");
        var implementations = new Dictionary<string, string> { ["default"] = "Use global setting (" + OpenGLDrivers.Label(OpenGLDrivers.GlobalDefault(repository.Preferences, architecture)) + ")" };
        foreach (var choice in OpenGLDrivers.Choices(architecture, app.PreferredWindowsOpenGL)) implementations.Add(choice.Key, choice.Value);
        var openGL = FormWindow.Choices(implementations, app.PreferredWindowsOpenGL);
        var openGLHelp = Field("OpenGL implementation", openGL, "")!;
        AutomationProperties.SetName(openGLHelp, "OpenGL help");
        AutomationProperties.SetLiveSetting(openGLHelp, AutomationLiveSetting.Polite);
        void UpdateOpenGLHelp()
        {
            if (openGL.SelectedValue is not string selected) return;
            if (selected == "default") selected = OpenGLDrivers.GlobalDefault(repository.Preferences, architecture);
            openGLHelp.Text = OpenGLDrivers.SelectionHelp(architecture, selected);
            AutomationProperties.SetHelpText(openGL, openGLHelp.Text);
        }
        openGL.SelectionChanged += (_, _) => UpdateOpenGLHelp(); UpdateOpenGLHelp();
        var backend = FormWindow.Choices(new() { ["wineDefault"] = "Use Wine's default", ["glx"] = "GLX", ["egl"] = "EGL" }, app.PreferredBackend); Field("Wine OpenGL interface", backend);
        var supported = new Button { Content = "Supported options", FontSize = 12, Padding = new Thickness(8, 2, 8, 2), Margin = new Thickness(12, 0, 0, 0) };
        supported.Click += (_, _) => Info(form, "Supported Boxedwine options", LaunchArguments.Help);
        var bw = FormWindow.Text(string.Join("\n", LaunchArguments.WithMouseSensitivity(app.BoxedwineArguments ?? [], 100)), true);
        var mouseTransfer = Field("Boxedwine arguments", bw, "", hint: "One option or value per line", action: supported)!;
        mouseTransfer.Visibility = Visibility.Collapsed;
        AutomationProperties.SetLiveSetting(mouseTransfer, AutomationLiveSetting.Polite);
        AutomationProperties.SetName(bw, "Boxedwine arguments — one option or value per line");
        void TransferMouseSensitivity()
        {
            var values = LaunchArguments.Lines(bw.Text);
            if (!values.Contains(LaunchArguments.MouseSensitivityOption)) return;
            int percent = LaunchArguments.MouseSensitivity(values);
            // Remove only the option/value lines, preserving other text and the caret's position.
            var remaining = new System.Text.StringBuilder();
            int offset = 0, caret = bw.CaretIndex, removedBeforeCaret = 0;
            bool removing = false;
            string[] lines = bw.Text.Split('\n');
            for (int i = 0; i < lines.Length; i++)
            {
                string line = lines[i]; int length = line.Length + (i < lines.Length - 1 ? 1 : 0);
                bool option = line.TrimEnd('\r') == LaunchArguments.MouseSensitivityOption;
                if (option) removing = true;
                if (removing)
                {
                    removedBeforeCaret += Math.Clamp(caret - offset, 0, length);
                    if (!option && !string.IsNullOrWhiteSpace(line)) removing = false;
                }
                else { remaining.Append(line); if (i < lines.Length - 1) remaining.Append('\n'); }
                offset += length;
            }
            mouse.Minimum = Math.Min(25, percent); mouse.Maximum = Math.Max(400, percent); mouse.Value = percent;
            bw.Text = remaining.ToString(); bw.CaretIndex = Math.Clamp(caret - removedBeforeCaret, 0, bw.Text.Length);
            mouseTransfer.Text = $"Mouse sensitivity set to {percent}% in General.";
            mouseTransfer.Visibility = Visibility.Visible;
        }
        void TryTransferMouseSensitivity()
        {
            try { TransferMouseSensitivity(); }
            catch (InvalidDataException) { /* Keep unfinished input editable; Save reports validation errors. */ }
        }
        bw.LostKeyboardFocus += (_, _) => TryTransferMouseSensitivity();
        // Paste fires before the text changes. Wait for insertion; ordinary typing transfers on leaving the field.
        DataObject.AddPastingHandler(bw, (_, _) => bw.Dispatcher.BeginInvoke(new Action(TryTransferMouseSensitivity), DispatcherPriority.Input));
        mouse.ValueChanged += (_, _) =>
        {
            mouseValue.Text = (int)Math.Round(mouse.Value) + "%";
            mouseTransfer.Visibility = Visibility.Collapsed;
        };
        mouseReset.Click += (_, _) => mouse.Value = 100;
        var args = FormWindow.Text(string.Join("\n", app.Arguments), true);
        Field("App arguments", args, "Spaces are preserved; omit surrounding quotes.", "One argument per line");
        AutomationProperties.SetName(args, "App arguments — one argument per line");
        AppEdit? result = null;
        void Save()
        {
            TransferMouseSensitivity();
            app.Name = name.Text.Trim(); app.Resolution = resolution.Text.Trim(); app.FullScreen = full.IsChecked == true;
            app.ChooseWindows((string)windows.SelectedValue); app.ChooseRenderer((string)renderer.SelectedValue); app.ChooseBackend((string)backend.SelectedValue);
            app.WindowsOpenGL = (string)openGL.SelectedValue;
            app.Arguments = LaunchArguments.Lines(args.Text);
            app.CdromImages = discs.Images.Count == 0 ? null : discs.Images;
            var overrides = LaunchArguments.Overrides(LaunchArguments.Lines(bw.Text));
            app.BoxedwineArguments = LaunchArguments.WithMouseSensitivity(overrides, (int)Math.Round(mouse.Value));
            repository.ValidateApp(app);
            result = new(app, support?.SelectedValue is "update" ? update : null, support?.SelectedValue is "rollback");
            form.DialogResult = true;
        }
        form.Cancel(); form.Button("Save", Save, true);
        WindowSizing.FitHeightOnOpen(form);
        form.ShowDialog(); return result;
    }
}
