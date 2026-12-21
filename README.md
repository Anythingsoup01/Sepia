# Ferret App Template

Using [Ferret](https://github.com/Anythingsoup01/Ferret), my application framework, I have built a basic application template.

## Getting started

First install the packages listed in [Ferret's README](https://github.com/Anythingsoup01/Ferret#1-install-the-packages). Linux only.

DocumentViewer also needs Poppler (to read PDFs), qpdf (to edit them), nlohmann-json (to save annotations), GTK 3 (for the file dialogs), fontconfig and HarfBuzz (to find system fonts, lay out text in them and embed them), libtiff, libwebp, libheif and librsvg (to show pictures), and libxml2 and Pango (to lay out e-books):

Ubuntu 24.04 or newer, Debian 13 or newer:
```
sudo apt install libpoppler-cpp-dev libqpdf-dev nlohmann-json3-dev libgtk-3-dev libfontconfig-dev libharfbuzz-dev zlib1g-dev libtiff-dev libwebp-dev libheif-dev librsvg2-dev libxml2-dev libpango1.0-dev
```

Fedora:
```
sudo dnf install poppler-cpp-devel qpdf-devel json-devel gtk3-devel fontconfig-devel harfbuzz-devel libtiff-devel libwebp-devel libheif-devel librsvg2-devel libxml2-devel pango-devel
```

Arch:
```
sudo pacman -S --needed poppler qpdf nlohmann-json gtk3 fontconfig harfbuzz libtiff libwebp libheif librsvg libxml2 pango
```

### 1. Clone

```
git clone --recursive https://github.com/Anythingsoup01/DocumentViewer MyApp
cd MyApp
```

If you cloned without `--recursive`, run `git submodule update --init --recursive`.

### 2. Name your app

```
./new-app.sh MyApp
```

This renames the folders, files, classes and build targets. You only run it once.

### 3. Build and run

```
cmake -B build
cmake --build build -j
./build/DocumentViewer/DocumentViewer
```

This makes a Debug build. For a Release build, use `cmake -B build -DCMAKE_BUILD_TYPE=Release`.

## Installing

To put it in the applications menu and open PDFs from the file manager:

```
scripts/install.sh
```

It builds a release copy and installs it in `~/.local`, with its icon and desktop entry. Add `--default-pdf` to make it the app PDFs open with, `--prefix /usr/local` to install for everyone (with `sudo`), or `--uninstall` to remove it. Tesseract is needed only to recognize text in scanned pages (`sudo pacman -S tesseract tesseract-data-eng`).

On Arch, `packaging/arch/PKGBUILD` builds a package instead: copy it to an empty folder and run `makepkg -si` there.

Opening a file while the app is running opens it in a new tab of the window already open. `DocumentViewer --new-window` starts a separate copy, and `--new` starts a new document from a template.

## Running on Windows (WSL2)

DocumentViewer only runs on Linux. On Windows, run it inside WSL2, which runs a real Linux system next to Windows. Its windows open on your Windows desktop like any other app.

You need Windows 11, or Windows 10 version 21H2 (build 19044) or newer. Older versions of Windows 10 can't show Linux windows.

### 1. Install WSL2 and Ubuntu

Open PowerShell **as administrator** and run:

```
wsl --install -d Ubuntu-24.04
```

Restart your computer when asked. After the restart, an Ubuntu window opens and asks you to choose a user name and password for Linux. They don't have to match your Windows account.

If WSL was already installed, update it instead, so it can show Linux windows:

```
wsl --update
```

Use Ubuntu 24.04 or newer. Older versions have versions of HarfBuzz and qpdf that are too old to build DocumentViewer.

### 2. Update your graphics driver

DocumentViewer draws with Vulkan. WSL2 can use your graphics card through the normal Windows driver, so install the latest driver from NVIDIA, AMD or Intel on **Windows**. Don't install a graphics driver inside Ubuntu.

### 3. Install the packages

Open **Ubuntu** from the Start menu. Everything from here on is typed in that window.

```
sudo apt update
sudo apt install git build-essential cmake pkg-config libwayland-dev libwayland-bin libxkbcommon-dev libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libvulkan-dev mesa-vulkan-drivers
sudo apt install libpoppler-cpp-dev libqpdf-dev nlohmann-json3-dev libgtk-3-dev libfontconfig-dev libharfbuzz-dev zlib1g-dev libtiff-dev libwebp-dev libheif-dev librsvg2-dev libxml2-dev libpango1.0-dev
```

The first `apt install` line is Ferret's packages, the second is DocumentViewer's.

### 4. Build and run

Clone into your Linux home folder, not a Windows drive under `/mnt/c`. Building from a Windows drive is many times slower.

```
cd ~
git clone --recursive https://github.com/Anythingsoup01/DocumentViewer
cd DocumentViewer
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/DocumentViewer/DocumentViewer
```

The window opens on your Windows desktop.

### Opening your Windows files

Your Windows drives are under `/mnt`. `C:\Users\You\Documents` is `/mnt/c/Users/You/Documents`. In the Open dialog, type `/` to enter a path, or open one straight from the command line:

```
./build/DocumentViewer/DocumentViewer "/mnt/c/Users/You/Documents/report.pdf"
```

Settings and the recent documents list are kept inside Linux, in `~/.config/DocumentViewer`.

### Using your Windows fonts

Ubuntu only comes with a few fonts. To pick from your Windows fonts in text boxes too, create `~/.config/fontconfig/fonts.conf` with:

```xml
<?xml version="1.0"?>
<!DOCTYPE fontconfig SYSTEM "fonts.dtd">
<fontconfig>
  <dir>/mnt/c/Windows/Fonts</dir>
</fontconfig>
```

Then run `fc-cache -f` and start DocumentViewer again.

### If something goes wrong

- **No window appears.** In PowerShell, run `wsl --update`, then `wsl --shutdown`, and open Ubuntu again. In Ubuntu, `echo $WAYLAND_DISPLAY $DISPLAY` should print something like `wayland-0 :0`. If it prints nothing, your Windows version is too old to show Linux windows.
- **It runs slowly, or fails to start with a Vulkan error.** Run `sudo apt install vulkan-tools`, then `vulkaninfo --summary`, to see which devices Vulkan found. If it only lists `llvmpipe`, drawing happens on the processor instead of the graphics card. That still works, but more slowly. Updating your Windows graphics driver usually fixes it.
- **The build fails on a missing package.** Check that Ubuntu is 24.04 or newer with `lsb_release -a`.

## Where things are

- `DocumentViewer/src/DocumentViewer/Core/Entrypoint.cpp` sets the window options and the menu bar, and adds your layers.
- `DocumentViewer/src/DocumentViewer/Layer/DocumentViewerLayer.cpp` is your first layer. Draw your UI in `OnUIRender`.
- Use `Application::Get().GetSettings()` to remember values between runs. They are saved in `~/.config/DocumentViewer/settings.yaml`.

## Adding files

The `CMakeLists.txt` files are generated by [Prebuild](https://github.com/Anythingsoup01/Prebuild). After adding or removing source files, or changing a `prebuild.lua`, run:

```
prebuild cmake
```

This also rewrites `CMakeLists.txt` files inside the `Ferret` submodule. Your app builds either way, but don't commit those changes to Ferret.

## License

Anyone is free to use this software however they choose, just so long as this file & the license is located __with__ the framework.

Thank you for your support.
