#!/usr/bin/env bash
# Builds Sepia for release and installs it, with its desktop entry
# and icon, so it's in the applications menu and can open PDFs from the
# file manager.
#
#   scripts/install.sh                 Build, and install into ~/.local
#   scripts/install.sh --default-pdf   ...and make it the app for PDFs
#   scripts/install.sh --uninstall     Remove what it installed
#
# Packages use --prefix /usr --destdir "$pkgdir" --skip-build, after
# building into --build-dir themselves.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
prefix="$HOME/.local"
destdir=""
build_dir="$root/build-release"
skip_build=0
default_pdf=0
uninstall=0

usage() {
  sed -n '2,12p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
  cat <<'USAGE'
Options:
  --prefix DIR      Where to install (default ~/.local)
  --destdir DIR     Stage the files under DIR, for packaging
  --build-dir DIR   The release build's folder (default build-release)
  --skip-build      Install what's already built
  --default-pdf     Open PDFs with it from now on
  --uninstall       Remove it from the prefix
USAGE
}

while [ $# -gt 0 ]; do
  case "$1" in
    --prefix) prefix="$2"; shift 2 ;;
    --destdir) destdir="$2"; shift 2 ;;
    --build-dir) build_dir="$2"; shift 2 ;;
    --skip-build) skip_build=1; shift ;;
    --default-pdf) default_pdf=1; shift ;;
    --uninstall) uninstall=1; shift ;;
    -h|--help) usage; exit 0 ;;
    *) echo "Unknown option: $1" >&2; usage >&2; exit 2 ;;
  esac
done

prefix="${prefix%/}"
target="$destdir$prefix"
app_dir="$target/lib/sepia"
id="io.github.anythingsoup01.Sepia"
share="$target/share"

# flatpak-builder sets FLATPAK_ID: it exports the desktop entry and icon
# itself, and runs Exec=sepia through flatpak.
flatpak="${FLATPAK_ID:+1}"

refresh_caches() {
  # Only for a real install: packages leave this to the package manager.
  [ -n "$destdir" ] && return 0
  [ -n "$flatpak" ] && return 0
  if command -v update-desktop-database >/dev/null; then
    update-desktop-database -q "$share/applications" || true
  fi
  if command -v gtk-update-icon-cache >/dev/null && [ -f "$share/icons/hicolor/index.theme" ]; then
    gtk-update-icon-cache -q -t -f "$share/icons/hicolor" || true
  fi
}

# What the app installed when it was called DocumentViewer.
remove_old_name() {
  rm -rf "$target/lib/DocumentViewer"
  rm -f "$target/bin/DocumentViewer" \
        "$share/applications/DocumentViewer.desktop" \
        "$share/icons/hicolor/scalable/apps/DocumentViewer.svg" \
        "$share/metainfo/DocumentViewer.metainfo.xml"
}

if [ "$uninstall" = 1 ]; then
  rm -rf "$app_dir"
  rm -f "$target/bin/sepia" \
        "$share/applications/$id.desktop" \
        "$share/icons/hicolor/scalable/apps/$id.svg" \
        "$share/metainfo/$id.metainfo.xml"
  remove_old_name
  refresh_caches
  echo "Removed Sepia from $prefix"
  exit 0
fi

if [ "$skip_build" = 0 ]; then
  # Ferret linked in, so the program needs nothing from the build tree.
  cmake -S "$root" -B "$build_dir" -DCMAKE_BUILD_TYPE=Release -DFERRET_SHARED=OFF
  cmake --build "$build_dir" -j"$(nproc)"
fi

exe="$build_dir/Sepia/Sepia"
modules=("$build_dir"/Modules/*/lib*Module.so)
if [ ! -x "$exe" ] || [ ! -e "${modules[0]}" ]; then
  echo "Nothing built in $build_dir" >&2
  exit 1
fi

# The program and its modules together; the modules are found beside it.
install -d "$app_dir/modules" "$target/bin"
install -m755 "$exe" "$app_dir/sepia"
rm -f "$app_dir"/modules/lib*Module.so
install -m755 "${modules[@]}" "$app_dir/modules/"
ln -sfn "../lib/sepia/sepia" "$target/bin/sepia"
[ -z "$destdir" ] && [ -z "$flatpak" ] && remove_old_name

install -Dm644 "$root/packaging/$id.svg" \
  "$share/icons/hicolor/scalable/apps/$id.svg"
install -Dm644 "$root/packaging/$id.metainfo.xml" \
  "$share/metainfo/$id.metainfo.xml"
# The applications menu may not search ~/.local/bin, so a private install
# names the program by its full path.
desktop="$share/applications/$id.desktop"
install -Dm644 "$root/packaging/$id.desktop" "$desktop"
if [ "$prefix" != "/usr" ] && [ -z "$flatpak" ]; then
  sed -i "s|^Exec=sepia|Exec=$prefix/bin/sepia|" "$desktop"
fi
refresh_caches

if [ "$default_pdf" = 1 ] && [ -z "$destdir" ]; then
  xdg-mime default "$id.desktop" application/pdf
  echo "PDFs now open with Sepia"
fi
echo "Installed Sepia in $prefix"
case ":$PATH:" in
  *":$prefix/bin:"*) ;;
  *) [ -z "$destdir" ] && [ -z "$flatpak" ] && echo "($prefix/bin isn't on PATH: start it from the applications menu, or add it)" ;;
esac
