// Copyright (C) 2026 The Boxedwine Team
// SPDX-License-Identifier: GPL-2.0-or-later
using System.IO;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Media;
using Boxedwine.UI;

internal static partial class Program
{
    private static void CheckThemes(string destination)
    {
        var window = new MainWindow(["--library", Path.Combine(destination, "themes-" + Guid.NewGuid())]);
        void CheckContrast(string name, Brush foreground)
        {
            var background = ((SolidColorBrush)((Panel)window.Content).Background).Color;
            var text = ((SolidColorBrush)foreground).Color;
            static double Luminance(Color c) => 0.2126 * c.ScR + 0.7152 * c.ScG + 0.0722 * c.ScB;
            double a = Luminance(background), b = Luminance(text);
            if ((Math.Max(a, b) + 0.05) / (Math.Min(a, b) + 0.05) < 4.5)
                throw new Exception($"{App.Appearance} {name} has insufficient contrast ({text} on {background}).");
        }
        void CheckLibrary(string name)
        {
            Render(window, Path.Combine(destination, name + "-library.png"));
            CheckContrast("heading", ((TextBlock)window.FindName("PageTitle")).Foreground);
            CheckContrast("button", ((Button)window.FindName("AddButton")).Foreground);
            CheckContrast("menu", ((MenuItem)window.FindName("AppMenu")).Foreground);
        }
        try
        {
            CheckLibrary("startup");
            new System.Windows.Interop.WindowInteropHelper(window).EnsureHandle();
            CheckDialog(window, "ShowSettings", [], Path.Combine(destination, "system-settings.png"), dialog =>
            {
                var choices = Descendants<ComboBox>(dialog).Single(c => AutomationProperties.GetName(c) == "App theme");
                foreach (string theme in new[] { "Dark", "Light", "System" })
                {
                    choices.SelectedValue = theme;
                    CheckLibrary(theme);
                    if (App.Appearance != theme || dialog.ThemeMode != window.ThemeMode)
                        throw new Exception($"Theme change to {theme} did not reach both windows.");
                    CheckContrast("settings label", Descendants<Label>(dialog).First(l => l.Target == choices).Foreground);
                }
            });
        }
        finally { window.Close(); }
        Console.WriteLine("PASS default startup and live System, Light and Dark theme contrast");
    }
}
