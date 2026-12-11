#!/usr/bin/env python3
"""Usage: check_translations.py [code ...]  (all languages when none is given)

Fails when a translation in i18n/mage_<code>.ts would show a broken or untranslated string.

Checked per message: it is finished and non-empty, it keeps the source's %1-style
placeholders and HTML tags, it keeps a trailing ellipsis or colon, and it contains
no Japanese kana (a sign the source was copied instead of translated).
"""
import glob
import os
import re
import sys
import xml.etree.ElementTree as ET

PLACEHOLDER = re.compile(r"%(?:n|L?\d+)")
TAG = re.compile(r"</?[a-zA-Z][^>]*>")
KANA = re.compile(r"[぀-ヿ]")
ELLIPSIS = ("…", "...")
COLONS = (":", "：")


def problems(source, translation, unfinished):
    if unfinished or not translation.strip():
        return ["not translated"]
    found = []
    if sorted(PLACEHOLDER.findall(source)) != sorted(PLACEHOLDER.findall(translation)):
        found.append("placeholders differ")
    if sorted(TAG.findall(source)) != sorted(TAG.findall(translation)):
        found.append("HTML tags differ")
    if source.rstrip().endswith(ELLIPSIS) != translation.rstrip().endswith(ELLIPSIS):
        found.append("trailing ellipsis differs")
    if source.rstrip().endswith(COLONS) != translation.rstrip().endswith(COLONS):
        found.append("trailing colon differs")
    if KANA.search(translation):
        found.append("contains Japanese kana")
    if (source[:1].isspace(), source[-1:].isspace()) != (translation[:1].isspace(), translation[-1:].isspace()):
        found.append("leading/trailing space differs")
    return found


def main():
    root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "i18n")
    codes = sys.argv[1:]
    files = [os.path.join(root, f"mage_{c}.ts") for c in codes] if codes else sorted(glob.glob(os.path.join(root, "mage_*.ts")))
    if not files:
        print("no .ts files found", file=sys.stderr)
        return 1
    failures = 0
    for path in files:
        count = 0
        for context in ET.parse(path).getroot().iter("context"):
            name = context.findtext("name")
            for message in context.iter("message"):
                source = message.findtext("source") or ""
                node = message.find("translation")
                forms = [f.text or "" for f in node.findall("numerusform")] if node is not None else []
                texts = forms or [(node.text or "") if node is not None else ""]
                unfinished = node is None or node.get("type") == "unfinished"
                count += 1
                for text in texts:
                    for problem in problems(source, text, unfinished):
                        failures += 1
                        print(f"{os.path.basename(path)}: [{name}] {source!r} -> {text!r}: {problem}")
        print(f"{os.path.basename(path)}: {count} messages")
    if failures:
        print(f"{failures} problem(s)", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
