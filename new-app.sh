#!/usr/bin/env bash
# Renames the template to your own app, in place. Run it once:
#   ./new-app.sh MyApp
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")"

fail() {
  echo "ERROR: $1" >&2
  exit 1
}

[[ $# -eq 1 ]] || fail "Usage: ./new-app.sh MyApp"
name=$1

# The name becomes a folder, a CMake target and part of a C++ class name.
[[ $name =~ ^[A-Za-z][A-Za-z0-9_]*$ ]] ||
  fail "'$name' must start with a letter and only use letters, numbers and _"

case ${name,,} in
ferret | imgui | glfw | vulkan | testapp | build | profiler | \
  all | clean | help | install | package | test | edit_cache | rebuild_cache)
  fail "'$name' is already used by Ferret or CMake"
  ;;
esac

[[ -d FerretApp/src/FerretApp ]] || fail "The template has already been renamed"
[[ ! -e $name ]] || fail "'$name' already exists"

# First turn every variation into one containing FerretApp, then replace that
# once. This keeps names that contain "FerretApp" themselves from breaking.
find FerretApp CMakeLists.txt prebuild.lua README.md .project.env -type f \
  -exec sed -i \
  -e 's/FerretAppTemplate/FerretApp/g' \
  -e 's/FerretLayer/FerretAppLayer/g' \
  -e 's/Ferret Example/FerretApp/g' \
  -e 's/FerretTemp/FerretApp/g' \
  -e "s/FerretApp/$name/g" {} +

mv FerretApp/src/FerretApp/Layer/FerretLayer.h "FerretApp/src/FerretApp/Layer/${name}Layer.h"
mv FerretApp/src/FerretApp/Layer/FerretLayer.cpp "FerretApp/src/FerretApp/Layer/${name}Layer.cpp"
mv FerretApp/src/FerretApp "FerretApp/src/$name"
mv FerretApp "$name"

echo "Renamed to $name. If you had already built it, delete the build folder."
echo "You can delete new-app.sh now."
