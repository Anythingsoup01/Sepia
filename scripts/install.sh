#!/usr/bin/env bash
# Builds DocumentViewer for release and installs it, with its desktop entry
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
app_dir="$target/lib/DocumentViewer"
share="$target/share"

refresh_caches() {
  # Only for a real install: packages leave this to the package manager.
  [ -n "$destdir" ] && return 0
  if command -v update-desktop-database >/dev/null; then
    update-desktop-database -q "$share/applications" || true
  fi
  if command -v gtk-update-icon-cache >/dev/null && [ -f "$share/icons/hicolor/index.theme" ]; then
    gtk-update-icon-cache -q -t -f "$share/icons/hicolor" || true
  fi
}

if [ "$uninstall" = 1 ]; then
  rm -rf "$app_dir"
  rm -f "$target/bin/DocumentViewer" \
        "$share/applications/DocumentViewer.desktop" \
        "$share/icons/hicolor/scalable/apps/DocumentViewer.svg" \
        "$share/metainfo/DocumentViewer.metainfo.xml"
  refresh_caches
  echo "Removed DocumentViewer from $prefix"
  exit 0
fi

if [ "$skip_build" = 0 ]; then
  # Ferret linked in, so the program needs nothing from the build tree.
  cmake -S "$root" -B "$build_dir" -DCMAKE_BUILD_TYPE=Release -DFERRET_SHARED=OFF
  cmake --build "$build_dir" -j"$(nproc)"
fi

exe="$build_dir/DocumentViewer/DocumentViewer"
modules=("$build_dir"/Modules/*/lib*Module.so)
if [ ! -x "$exe" ] || [ ! -e "${modules[0]}" ]; then
  echo "Nothing built in $build_dir" >&2
  exit 1
fi

# The program and its modules together; the modules are found beside it.
install -d "$app_dir/modules" "$target/bin"
install -m755 "$exe" "$app_dir/DocumentViewer"
rm -f "$app_dir"/modules/lib*Module.so
install -m755 "${modules[@]}" "$app_dir/modules/"
ln -sfn "../lib/DocumentViewer/DocumentViewer" "$target/bin/DocumentViewer"

install -Dm644 "$root/packaging/DocumentViewer.svg" \
  "$share/icons/hicolor/scalable/apps/DocumentViewer.svg"
install -Dm644 "$root/packaging/DocumentViewer.metainfo.xml" \
  "$share/metainfo/DocumentViewer.metainfo.xml"
# The applications menu may not search ~/.local/bin, so a private install
# names the program by its full path.
desktop="$share/applications/DocumentViewer.desktop"
install -Dm644 "$root/packaging/DocumentViewer.desktop" "$desktop"
if [ "$prefix" != "/usr" ]; then
  sed -i "s|^Exec=DocumentViewer|Exec=$prefix/bin/DocumentViewer|" "$desktop"
fi
refresh_caches

if [ "$default_pdf" = 1 ] && [ -z "$destdir" ]; then
  xdg-mime default DocumentViewer.desktop application/pdf
  echo "PDFs now open with DocumentViewer"
fi
echo "Installed DocumentViewer in $prefix"
case ":$PATH:" in
  *":$prefix/bin:"*) ;;
  *) [ -z "$destdir" ] && echo "($prefix/bin isn't on PATH: start it from the applications menu, or add it)" ;;
esac
