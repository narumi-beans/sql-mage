#!/bin/sh
# Refreshes i18n/mage_<code>.ts from the tr() calls in src/ and the forms in ui/.
# Existing translations are kept; strings that left the source are dropped.
set -eu
cd "$(dirname "$0")/.."
for code in en zh_CN es ko pt_BR; do
    lupdate -silent -no-obsolete -locations none -source-language ja_JP -target-language "$code" \
        src ui -ts "i18n/mage_$code.ts"
done
