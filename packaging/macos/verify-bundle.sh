#!/bin/sh
# Fails unless MAGE.app is self-contained, validly signed and able to start.
#   verify-bundle.sh <MAGE.app>
set -eu

app=$1
here=$(cd "$(dirname "$0")" && pwd)

list=$(mktemp)
"$here/list-macho.sh" "$app" > "$list"
trap 'rm -f "$list"' EXIT

# Every load command and rpath must stay inside the bundle or name a system library,
# and every @rpath reference must name a file in Contents/Frameworks.
bad=$(while read -r file; do
    { otool -L "$file" | grep -v ':$' | awk '{ print $1 }'
      otool -l "$file" | awk '$1 == "cmd" { rpath = ($2 == "LC_RPATH") } rpath && $1 == "path" { print $2 }'
    } | while read -r ref; do
        case $ref in
            (@rpath/*) [ -e "$app/Contents/Frameworks/${ref#@rpath/}" ] || echo "$file -> $ref (not in the bundle)" ;;
            (@executable_path/*|@loader_path/*|/usr/lib/*|/System/*) ;;
            (*) echo "$file -> $ref" ;;
        esac
    done
done < "$list")
if [ -n "$bad" ]; then
    echo "FAIL Mach-O files refer outside the bundle:"
    echo "$bad"
    exit 1
fi
echo "ok   $(wc -l < "$list" | tr -d ' ') Mach-O files, none refers outside the bundle or the system"

codesign --verify --deep --strict "$app"
echo "ok   codesign --verify --deep --strict"

binary="$app/Contents/MacOS/MAGE"
version=$(QT_QPA_PLATFORM=offscreen "$binary" --version)
case $version in
    "MAGE "[0-9]*) echo "ok   --version prints '$version'" ;;
    *) echo "FAIL --version printed '$version'"; exit 1 ;;
esac

# dyld prints the real path of each library that it loads. Paths under /System and /usr/lib
# are the OS. Every other path must be inside the bundle, libmariadb included.
real_app=$(cd "$app" && pwd -P)
loaded=$(DYLD_PRINT_LIBRARIES=1 QT_QPA_PLATFORM=offscreen "$binary" --version 2>&1 >/dev/null \
    | sed -n 's/^dyld\[[0-9]*\]: <[^>]*> //p')
foreign=$(echo "$loaded" | grep -v -E "^(/System/|/usr/lib/|$real_app/)" || true)
if [ -n "$foreign" ]; then
    echo "FAIL dyld loaded libraries from outside the bundle:"
    echo "$foreign"
    exit 1
fi
mariadb=$(echo "$loaded" | grep "^$real_app/Contents/Frameworks/libmariadb" || true)
[ -n "$mariadb" ] || { echo "FAIL dyld did not load libmariadb from the bundle"; exit 1; }
echo "ok   dyld loads ${mariadb#"$real_app"/} and no library from outside the bundle or the system"

grep -q '^Translations = Resources/translations$' "$app/Contents/Resources/qt.conf" || {
    echo "FAIL qt.conf does not point at Resources/translations"; exit 1; }
catalogues=$(cd "$app/Contents/Resources/translations" && ls qtbase_*.qm | tr '\n' ' ')
echo "ok   Qt catalogues in the bundle: $catalogues"
