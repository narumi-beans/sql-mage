#!/bin/sh
# Makes an installed MAGE.app self-contained and signs it.
#   deploy-bundle.sh <MAGE.app> <macdeployqt> <Qt library dir> <codesign identity, "-" for ad hoc>
# cmake --install and cpack run this script (see cmake/PackagingMacOS.cmake). The install
# rules have already put libmariadb, the Qt plugins, qt.conf and the translations in place.
set -eu

app=$1
macdeployqt=$2
qt_libdir=$3
identity=$4
here=$(cd "$(dirname "$0")" && pwd)
frameworks="$app/Contents/Frameworks"

# macdeployqt copies the libraries that the listed binaries load and rewrites the install
# names to point into the bundle. It looks up @rpath references in "<bundle>/../lib",
# which is where a Homebrew Qt needs help: its libraries refer to each other through @rpath.
lib_link="$(dirname "$app")/lib"
if [ ! -e "$lib_link" ]; then
    ln -s "$qt_libdir" "$lib_link"
    trap 'rm -f "$lib_link"' EXIT
fi
set -- "$macdeployqt" "$app" -no-plugins -always-overwrite -verbose=1
for binary in "$frameworks"/*.dylib "$app"/Contents/PlugIns/*/*.dylib; do
    set -- "$@" "-executable=$binary"
done
"$@"

list=$(mktemp)
"$here/list-macho.sh" "$app" > "$list"

while read -r file; do
    # Homebrew libraries keep an absolute path as their id and carry rpaths into /opt/homebrew.
    case $file in
        ("$frameworks"/*) install_name_tool -id "@rpath/${file#"$frameworks"/}" "$file" 2>/dev/null ;;
    esac
    otool -l "$file" | awk '$1 == "cmd" { rpath = ($2 == "LC_RPATH") } rpath && $1 == "path" && $2 ~ /^\// { print $2 }' \
        | while read -r rpath; do install_name_tool -delete_rpath "$rpath" "$file" 2>/dev/null; done
done < "$list"

# A bundle cannot run on a system older than the newest minimum among its binaries.
# Homebrew libraries are built for the macOS release of the build machine.
min_version=$(while read -r file; do
    otool -l "$file" | awk '$1 == "minos" { print $2 }'
done < "$list" | sort -t. -k1,1n -k2,2n | tail -1)
rm -f "$list"
plutil -replace LSMinimumSystemVersion -string "$min_version" "$app/Contents/Info.plist"

# macdeployqt and install_name_tool edit signed binaries, which leaves them with invalid
# signatures. An arm64 Mac refuses to run those, so the whole bundle is signed again.
if [ "$identity" = "-" ]; then
    codesign --force --deep --sign - "$app"
else
    codesign --force --deep --options runtime --timestamp --sign "$identity" "$app"
fi

"$here/verify-bundle.sh" "$app"
echo "deployed $app (minimum macOS $min_version, codesign identity '$identity')"
