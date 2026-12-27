# Sepia

**A fast PDF editor and e-book reader for Linux.** *(Formerly DocumentViewer.)* Change the text already on a PDF's pages, fill in and sign forms, redact, mark up and comment. It also reads EPUB e-books, which you can annotate as you read and fix when they're badly made, and opens pictures. It's free and open source.

![The start page, with recent PDFs and e-books](docs/screenshots/start-page.png)

## What it does

### Edit PDFs

![Changing a flyer's title, right on the page](docs/screenshots/pdf-editing.png)

- **Change the text that's already there.** Click a line on the page and retype it. Its font, size and colour are matched as closely as your installed fonts allow.
- **Add text boxes and pictures** with any font on your system. Bold, italic, underline, colours and alignment work as they do in a word processor.
- **Mark up and comment.** Highlight, underline, strike out, sticky notes, shapes and freehand ink. All comments are in one list in the sidebar.
- **Forms and signatures.** Fill in PDF forms, and sign with a drawn, typed or picture signature.
- **Redact** text and parts of pictures. They're removed from the file for good, not just covered up.
- **Text recognition (OCR)** makes scanned pages searchable and copyable, using Tesseract.
- **Pages.** Rotate, delete, reorder, combine documents, split, and extract pages. Export pages as PNG, JPEG or plain text.
- **New documents.** Start from blank or from a template: resume, letter, flyer, invoice, meeting notes, certificate.
- **Autosave.** Your changes are kept as you work, and can be recovered if the app closes unexpectedly.
- Open password-protected PDFs, and print.

![Starting a new document from a template](docs/screenshots/templates.png)

### Read and annotate e-books

![Two pages of an illustrated e-book, with a sentence being highlighted](docs/screenshots/ebook-reading.png)

- EPUB books are laid out by Sepia's own engine: styled text, pictures, drop caps, links and the table of contents.
- **Highlight, underline and add notes while you read**, without leaving reading mode. Select text and a small bar appears. Notes are kept by the app, so the book file isn't changed.
- Notes appear beside the page, and every note in a book is in the Comments list.

![A highlighted line with its note beside the page](docs/screenshots/ebook-notes.png)

### Fix badly made e-books

![Editing an e-book, with the Clean Up menu open](docs/screenshots/ebook-editing.png)

- **Edit the text on the page:** type, set paragraph styles (headings, body text), bold and italic, alignment, and add new chapters.
- **Clean Up** fixes a whole book at once. It can join lines broken mid-sentence (common in scanned or converted books), drop the book's own fonts for your reader's, and rebuild the table of contents from the headings.
- **Book Details** edits the title, author and language.

### Pleasant to read with

![Night mode and two pages side by side](docs/screenshots/night-mode.png)

- Tabs, with one window for all your documents. Opening a file from the file manager adds a tab.
- Find, copy text, and follow links and the table of contents.
- Night mode, two pages side by side, fit page or fit width, full screen (F11) and presenting (F5).
- Pictures open too: PNG, JPEG, GIF, BMP, TGA, TIFF, WebP, HEIC/HEIF, AVIF and SVG.
- **Light on your computer.** It only draws when something changes, so an open document uses no processor time while you read. E-books are read from the file as needed rather than all kept in memory.

## Install

Sepia runs on Linux. On Windows it runs inside WSL2: see [Running on Windows](#running-on-windows-wsl2).

### Arch Linux

Install it from the AUR, with an AUR helper such as `yay` or `paru`:

```
yay -S sepia
```

`sepia` is the latest release. `sepia-git` builds the newest code instead. Their PKGBUILDs are also in `packaging/arch/`: to build one by hand, copy it to an empty folder and run `makepkg -si` there.

### Flatpak

`packaging/flatpak/io.github.anythingsoup01.Sepia.yml` builds Sepia as a Flatpak, with everything it needs, for any distribution. With [flatpak-builder](https://docs.flatpak.org/en/latest/flatpak-builder.html) and the GNOME SDK installed:

```
flatpak run org.flatpak.Builder --user --install --force-clean build-flatpak packaging/flatpak/io.github.anythingsoup01.Sepia.yml
flatpak run io.github.anythingsoup01.Sepia
```

### Other distributions

Build it from source (below), then run:

```
scripts/install.sh
```

It builds a release copy and installs it in `~/.local`, with its icon and desktop entry, so it appears in your applications menu and opens files from the file manager.

- `--default-pdf` makes it the app PDFs open with.
- `--prefix /usr/local` installs it for everyone (run it with `sudo`).
- `--uninstall` removes it.

Text recognition needs Tesseract and its English data, for example `sudo pacman -S tesseract tesseract-data-eng` or `sudo apt install tesseract-ocr`. Everything else works without it.

### Using it

Opening a file while the app is running adds it as a tab in the window that's already open. `sepia --new-window` starts a separate copy, and `sepia --new` starts a new document from a template.

Press **Ctrl+E**, or the **Edit** button at the top right, to switch a document between reading and editing.

## Build from source

You need a C++20 compiler, CMake, Vulkan, and these libraries.

**Ubuntu 24.04+ / Debian 13+**

```
sudo apt install git build-essential cmake pkg-config libwayland-dev libwayland-bin libxkbcommon-dev libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libvulkan-dev mesa-vulkan-drivers
sudo apt install libpoppler-cpp-dev libqpdf-dev nlohmann-json3-dev libgtk-3-dev libfontconfig-dev libharfbuzz-dev zlib1g-dev libtiff-dev libwebp-dev libheif-dev librsvg2-dev libxml2-dev libpango1.0-dev
```

**Fedora**

```
sudo dnf install poppler-cpp-devel qpdf-devel json-devel gtk3-devel fontconfig-devel harfbuzz-devel libtiff-devel libwebp-devel libheif-devel librsvg2-devel libxml2-devel pango-devel
```

**Arch**

```
sudo pacman -S poppler qpdf nlohmann-json gtk3 fontconfig harfbuzz libtiff libwebp libheif librsvg libxml2 pango
```

The packages for Fedora and Arch are Sepia's own. [Ferret](https://github.com/Anythingsoup01/Ferret), the framework it's built on, lists the windowing and Vulkan packages it needs in its README.

Then:

```
git clone --recursive https://github.com/Anythingsoup01/Sepia
cd Sepia
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/Sepia/Sepia
```

If you cloned without `--recursive`, run `git submodule update --init --recursive` first. Leave out `-DCMAKE_BUILD_TYPE=Release` for a debug build.

## Running on Windows (WSL2)

Sepia only runs on Linux. On Windows, run it inside WSL2, which runs a real Linux system next to Windows. Its windows open on your Windows desktop like any other app.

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

Use Ubuntu 24.04 or newer. Older versions have versions of HarfBuzz and qpdf that are too old to build Sepia.

### 2. Update your graphics driver

Sepia draws with Vulkan. WSL2 can use your graphics card through the normal Windows driver, so install the latest driver from NVIDIA, AMD or Intel on **Windows**. Don't install a graphics driver inside Ubuntu.

### 3. Install the packages

Open **Ubuntu** from the Start menu. Everything from here on is typed in that window.

```
sudo apt update
sudo apt install git build-essential cmake pkg-config libwayland-dev libwayland-bin libxkbcommon-dev libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libvulkan-dev mesa-vulkan-drivers
sudo apt install libpoppler-cpp-dev libqpdf-dev nlohmann-json3-dev libgtk-3-dev libfontconfig-dev libharfbuzz-dev zlib1g-dev libtiff-dev libwebp-dev libheif-dev librsvg2-dev libxml2-dev libpango1.0-dev
```

The first `apt install` line is Ferret's packages, the second is Sepia's.

### 4. Build and run

Clone into your Linux home folder, not a Windows drive under `/mnt/c`. Building from a Windows drive is many times slower.

```
cd ~
git clone --recursive https://github.com/Anythingsoup01/Sepia
cd Sepia
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/Sepia/Sepia
```

The window opens on your Windows desktop.

### Opening your Windows files

Your Windows drives are under `/mnt`. `C:\Users\You\Documents` is `/mnt/c/Users/You/Documents`. In the Open dialog, type `/` to enter a path, or open one straight from the command line:

```
./build/Sepia/Sepia "/mnt/c/Users/You/Documents/report.pdf"
```

Settings and the recent documents list are kept inside Linux, in `~/.config/Sepia`.

### Using your Windows fonts

Ubuntu only comes with a few fonts. To pick from your Windows fonts in text boxes too, create `~/.config/fontconfig/fonts.conf` with:

```xml
<?xml version="1.0"?>
<!DOCTYPE fontconfig SYSTEM "fonts.dtd">
<fontconfig>
  <dir>/mnt/c/Windows/Fonts</dir>
</fontconfig>
```

Then run `fc-cache -f` and start Sepia again.

### If something goes wrong

- **No window appears.** In PowerShell, run `wsl --update`, then `wsl --shutdown`, and open Ubuntu again. In Ubuntu, `echo $WAYLAND_DISPLAY $DISPLAY` should print something like `wayland-0 :0`. If it prints nothing, your Windows version is too old to show Linux windows.
- **It runs slowly, or fails to start with a Vulkan error.** Run `sudo apt install vulkan-tools`, then `vulkaninfo --summary`, to see which devices Vulkan found. If it only lists `llvmpipe`, drawing happens on the processor instead of the graphics card. That still works, but more slowly. Updating your Windows graphics driver usually fixes it.
- **The build fails on a missing package.** Check that Ubuntu is 24.04 or newer with `lsb_release -a`.

## For developers

- `Sepia/` is the app: the window, tabs, toolbars and views.
- `DocumentCore/` is the interface the file formats implement.
- `Modules/` holds one library per format, each loaded only when needed: `PDF` and `Image` for reading, `EPUB` for e-books, `DOCX` for Word documents, `PPTX` for PowerPoint presentations, `XLSX` for Excel spreadsheets, and `PDFEdit`, `EPUBEdit`, `DOCXEdit`, `PPTXEdit` and `XLSXEdit` for editing and new documents.
- `Ferret/` is the framework (Vulkan, Dear ImGui, GLFW), as a submodule.

The `CMakeLists.txt` files are generated by [Prebuild](https://github.com/Anythingsoup01/Prebuild). After adding or removing source files, or changing a `prebuild.lua`, run:

```
prebuild cmake
```

This also rewrites the `CMakeLists.txt` files inside the `Ferret` submodule. The app builds either way, but don't commit those changes to Ferret.

Bug reports, ideas and code are welcome: see [CONTRIBUTING.md](CONTRIBUTING.md) for how to report a bug well and how the code fits together.

## License

Sepia is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version. See [LICENSE.TXT](LICENSE.TXT).

Sepia is distributed in the hope that it will be useful, but without any warranty; without even the implied warranty of merchantability or fitness for a particular purpose.

[Ferret](https://github.com/Anythingsoup01/Ferret), the framework Sepia is built on, has its own license (Apache-2.0). The libraries Sepia uses, such as Poppler, qpdf, Pango, HarfBuzz, GTK, libheif, librsvg, Dear ImGui and GLFW, keep their own licenses too.

The books in the screenshots are public-domain Project Gutenberg editions.

### Disclosure

AI was used strictly for determining what libraries and software design would best suite what I was wanting for this project.

AI was also used to help generate commit messages and setup releases, it's not much of an excuse but I completely suck at jotting down in detail what I do across dozens of files with up to thousands of lines for some features.

Thank you for your understanding on this matter!
