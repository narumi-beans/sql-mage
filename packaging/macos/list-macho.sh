#!/bin/sh
# Prints the path of every Mach-O file in a bundle, one per line.
set -eu
find "$1" -type f | while read -r file; do
    if file -b "$file" | grep -q '^Mach-O'; then
        echo "$file"
    fi
done
