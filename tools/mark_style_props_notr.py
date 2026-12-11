#!/usr/bin/env python3
"""Mark QSS-only dynamic properties in ui/*.ui as notr="true".

uic sets translatable string properties in retranslateUi(), at the end of setupUi().
Widgets polished before that never match selectors such as QFrame[role="segmented"].
With notr="true", uic sets the property right after constructing the widget.
Idempotent: python3 tools/mark_style_props_notr.py
"""
import re
from pathlib import Path

STYLE_PROPS = ("role", "label")
root = Path(__file__).resolve().parent.parent
pattern = re.compile(
    r'(<property name="(?:%s)" stdset="0">\s*<string)(>)' % "|".join(STYLE_PROPS))

for ui in sorted((root / "ui").glob("*.ui")):
    text = ui.read_text(encoding="utf-8")
    new, count = pattern.subn(r'\1 notr="true"\2', text)
    if count:
        ui.write_text(new, encoding="utf-8")
    print(f"{ui.name}: {count} properties marked")
