#!/usr/bin/env python3
"""Removes the white halo a chroma-key cut leaves around a sprite.

  tools/clean_sprite_fringe.py [--check] sheet.png...

A halo pixel is nearly white, touches a transparent pixel and sits against the dark outline of the
sprite. Peeling it takes the outermost layer only, up to three times. The soft whites inside a smoke
cloud or a sparkle are not touched: they are not on the outside of a dark line.
--check only reports how many pixels it would take.
"""
import sys
from PIL import Image


def luminance(p):
    return (p[0] * 299 + p[1] * 587 + p[2] * 114) / 1000


def halo(px, w, h):
    found = []
    for y in range(h):
        for x in range(w):
            p = px[x, y]
            if p[3] <= 40 or luminance(p) < 175 or max(p[:3]) - min(p[:3]) > 45:
                continue
            around = [(x + dx, y + dy) for dx in (-1, 0, 1) for dy in (-1, 0, 1) if dx or dy]
            if not any(not (0 <= nx < w and 0 <= ny < h) or px[nx, ny][3] <= 40 for nx, ny in around):
                continue
            near = [(x + dx, y + dy) for dx in range(-2, 3) for dy in range(-2, 3)]
            if any(0 <= nx < w and 0 <= ny < h and px[nx, ny][3] > 40 and luminance(px[nx, ny]) < 110 for nx, ny in near):
                found.append((x, y))
    return found


def clean(path, check):
    im = Image.open(path).convert("RGBA")
    px = im.load()
    cell = im.height
    removed = 0
    for left in range(0, im.width - cell + 1, cell):
        frame = im.crop((left, 0, left + cell, cell))
        fp = frame.load()
        for _ in range(3):
            pixels = halo(fp, cell, cell)
            if not pixels:
                break
            for x, y in pixels:
                fp[x, y] = (0, 0, 0, 0)
            removed += len(pixels)
        if not check:
            im.paste(frame, (left, 0))
    if not check:
        im.save(path)
    return removed


if __name__ == "__main__":
    args = sys.argv[1:]
    check = "--check" in args
    for path in [a for a in args if a != "--check"]:
        print(f"{path}: {clean(path, check)} pixels")
