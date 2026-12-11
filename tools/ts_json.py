#!/usr/bin/env python3
"""Moves translations between i18n/mage_<code>.ts and a flat JSON file a translator edits.

  tools/ts_json.py export <code> <file.json>   unfinished messages -> [{"context", "source", "comment", "translation"}]
                                               (a plural message has "numerus": true and one translation per form)
  tools/ts_json.py import <code> <file.json>   fills those translations back in and marks them finished

Import matches on (context, source) and leaves every other message untouched, so it is safe to rerun.
"""
import json
import os
import sys
import xml.etree.ElementTree as ET

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "i18n")


def ts_path(code):
    return os.path.join(ROOT, f"mage_{code}.ts")


def messages(tree):
    for context in tree.getroot().iter("context"):
        name = context.findtext("name")
        for message in context.iter("message"):
            yield name, message


def export(code, out):
    tree = ET.parse(ts_path(code))
    items = []
    for name, message in messages(tree):
        node = message.find("translation")
        if node is not None and node.get("type") != "unfinished" and (node.text or "").strip():
            continue
        item = {"context": name, "source": message.findtext("source") or "",
                "comment": message.findtext("comment") or "", "translation": ""}
        if message.get("numerus") == "yes":
            forms = len(node.findall("numerusform")) if node is not None else 1
            item.update(numerus=True, translation=[""] * max(forms, 1))
        items.append(item)
    with open(out, "w", encoding="utf-8") as f:
        json.dump(items, f, ensure_ascii=False, indent=1)
    print(f"{len(items)} unfinished messages -> {out}")


def import_(code, src):
    with open(src, encoding="utf-8") as f:
        wanted = {(i["context"], i["source"]): i["translation"] for i in json.load(f)
                  if all(t.strip() for t in ([i["translation"]] if isinstance(i["translation"], str) else i["translation"]))
                  and i["translation"]}
    path = ts_path(code)
    tree = ET.parse(path)
    filled = 0
    for name, message in messages(tree):
        text = wanted.get((name, message.findtext("source") or ""))
        if text is None:
            continue
        node = message.find("translation")
        if node is None:
            node = ET.SubElement(message, "translation")
        if isinstance(text, list):
            for form in list(node):
                node.remove(form)
            for form in text:
                ET.SubElement(node, "numerusform").text = form
        else:
            node.text = text
        node.attrib.pop("type", None)
        filled += 1
    header = '<?xml version="1.0" encoding="utf-8"?>\n<!DOCTYPE TS>\n'
    body = ET.tostring(tree.getroot(), encoding="unicode")
    with open(path, "w", encoding="utf-8") as f:
        f.write(header + body + "\n")
    print(f"{filled} of {len(wanted)} translations written to {path}")


if __name__ == "__main__":
    if len(sys.argv) != 4 or sys.argv[1] not in ("export", "import"):
        print(__doc__, file=sys.stderr)
        sys.exit(2)
    (export if sys.argv[1] == "export" else import_)(sys.argv[2], sys.argv[3])
