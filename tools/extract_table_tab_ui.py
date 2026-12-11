#!/usr/bin/env python3
"""Move the tablePage subtree of ui/MainWindow.ui into its own form, ui/TableTab.ui.

Each center tab owns one table view, so the view became a form class (TableTab)
instead of a single page inside MainWindow. objectNames and dynamic properties
are kept so the stylesheet applies unchanged; backButton/forwardButton are dropped
because a tab shows one table for its whole life.

Works on text lines (not an XML round-trip) so the rest of MainWindow.ui stays
byte-identical. Idempotent: when MainWindow.ui no longer has tablePage, it does nothing.
Run tools/mark_style_props_notr.py afterwards.
"""
from pathlib import Path

root = Path(__file__).resolve().parent.parent
main_ui = root / "ui" / "MainWindow.ui"
tab_ui = root / "ui" / "TableTab.ui"

DROPPED_WIDGETS = ("backButton", "forwardButton")


def indent_of(line):
    return len(line) - len(line.lstrip(" "))


def block_end(lines, start):
    """Index of the line closing the element opened at lines[start]."""
    tag = lines[start].strip()[1:].split()[0].rstrip(">")
    closing = " " * indent_of(lines[start]) + "</%s>" % tag
    for i in range(start + 1, len(lines)):
        if lines[i] == closing:
            return i
    raise SystemExit("unbalanced <%s> at line %d" % (tag, start + 1))


def drop_items(lines, names):
    out, i = [], 0
    while i < len(lines):
        if lines[i].strip() == "<item>" and i + 1 < len(lines) and any(
                lines[i + 1].strip().startswith('<widget class="QToolButton" name="%s"' % n) for n in names):
            i = block_end(lines, i) + 1
            continue
        out.append(lines[i])
        i += 1
    return out


def main():
    lines = main_ui.read_text(encoding="utf-8").split("\n")
    opening = '<widget class="QWidget" name="tablePage">'
    starts = [i for i, l in enumerate(lines) if l.strip() == opening]
    if not starts:
        print("MainWindow.ui has no tablePage; nothing to do")
        return
    start = starts[0]
    end = block_end(lines, start)

    shift = indent_of(lines[start]) - 1
    body = [l[shift:] if l.startswith(" " * shift) else l for l in lines[start:end + 1]]
    body[0] = ' <widget class="QWidget" name="TableTab">'
    body = drop_items(body, DROPPED_WIDGETS)
    form = ['<?xml version="1.0" encoding="UTF-8"?>', '<ui version="4.0">', ' <class>TableTab</class>']
    form += body
    form += [' <resources />', ' <connections />', ' <buttongroups>', '  <buttongroup name="subTabGroup" />',
             ' </buttongroups>', '</ui>', '']
    tab_ui.write_text("\n".join(form), encoding="utf-8")

    rest = lines[:start] + lines[end + 1:]
    # subTabGroup's buttons moved to TableTab.ui.
    rest = [l for l in rest if l.strip() != '<buttongroup name="subTabGroup" />']
    main_ui.write_text("\n".join(rest), encoding="utf-8")
    print("wrote %s (%d lines); removed %d lines from %s" % (
        tab_ui.name, len(form), len(lines) - len(rest), main_ui.name))


if __name__ == "__main__":
    main()
