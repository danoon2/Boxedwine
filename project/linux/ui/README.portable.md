# Boxedwine for Linux

Extract the entire ZIP and keep the files together. Open a terminal in the
`portable` folder, where you see `boxedwine-ui`.

## Install the required packages

Run the command for your distribution once.

**Debian 13+, Ubuntu 24.04+ or Linux Mint 22+**

```sh
sudo apt install python3-gi gir1.2-gtk-4.0 gir1.2-adw-1 libsdl2-2.0-0 \
  libcurl4t64 libgl1 libx11-6 libwayland-client0 libvulkan1 \
  ca-certificates hicolor-icon-theme zenity
```

**Fedora**

```sh
sudo dnf install python3-gobject gtk4 libadwaita sdl2-compat \
  libcurl libglvnd-glx libX11 libwayland-client vulkan-loader \
  ca-certificates hicolor-icon-theme zenity
```

## Start Boxedwine

```sh
./boxedwine-ui
```

If you see “Permission denied”, run `chmod +x boxedwine-ui Runtime/boxedwine-engine`
and try again.

Choose **Demos** to try a game, or drag a Windows installer into the window.
Boxedwine will offer to download Windows support when you first need it.

## Help

- [Boxedwine website](https://boxedwine.org/)
- [Ask a question on GitHub](https://github.com/danoon2/Boxedwine/discussions)
- [Report a bug on GitHub](https://github.com/danoon2/Boxedwine/issues)
