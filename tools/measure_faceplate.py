#!/usr/bin/env python3
"""HEM-13-CLEANER - faceplate / parts-sheet measuring tool (offline, dev-only).

These are the measurements used to fill kSlots / kSprites in include/hem13/Manifest.hpp.
They are NOT used at build or run time; the manifest is the single source of truth.

  python3 tools/measure_faceplate.py regions  assets/faceplate.png  [luma_threshold=40]
      Dark-cutout segmentation of the empty 3840x2160 faceplate: prints x, y, w, h,
      area and fill ratio of every dark socket region inside the control area.
  python3 tools/measure_faceplate.py circles  assets/faceplate.png
      Hough-circle search for round knob sockets (centre must be dark): x, y, r, mean luma.
  python3 tools/measure_faceplate.py sprites  assets/parts_sheet.png
      Connected parts on the green-screen sheet: x, y, w, h, area (pixel crops for kSprites).

Requires: numpy, scipy, pillow (regions/sprites) and opencv-python (circles).
"""
import sys

import numpy as np
from PIL import Image
from scipy import ndimage

# Control area of the 3840x2160 faceplate (excludes header art, rack ears and footer).
Y0, Y1, X0, X1 = 600, 1780, 330, 3520


def regions(path, thr=40):
    im = np.asarray(Image.open(path).convert("L")).astype(np.int32)
    m = im < thr
    m[:Y0, :] = False
    m[Y1:, :] = False
    m[:, :X0] = False
    m[:, X1:] = False
    m = ndimage.binary_opening(m, iterations=2)
    lab, _ = ndimage.label(m)
    out = []
    for i, s in enumerate(ndimage.find_objects(lab)):
        h = s[0].stop - s[0].start
        w = s[1].stop - s[1].start
        area = int((lab[s] == i + 1).sum())
        if area < 300:
            continue
        out.append((s[1].start, s[0].start, w, h, area, round(area / (w * h), 2)))
    out.sort(key=lambda t: (t[1] // 30, t[0]))
    print(len(out), "regions (x, y, w, h, area, fill)")
    for o in out:
        print(o)


def circles(path):
    import cv2
    im = cv2.imread(path, cv2.IMREAD_GRAYSCALE)
    b = cv2.medianBlur(im, 5)
    c = cv2.HoughCircles(b, cv2.HOUGH_GRADIENT, dp=1, minDist=40, param1=80, param2=28, minRadius=12, maxRadius=130)
    if c is None:
        print("0 circles")
        return
    c = np.round(c[0]).astype(int)
    c = [t for t in c if Y0 < t[1] < Y1 and X0 + 10 < t[0] < X1 - 20]
    res = []
    for x, y, r in c:
        patch = im[max(0, y - r // 3):y + r // 3, max(0, x - r // 3):x + r // 3]
        res.append((int(x), int(y), int(r), int(patch.mean())))
    res = [t for t in res if t[3] < 40]          # socket centres are dark
    res.sort(key=lambda t: (t[1] // 40, t[0]))
    print(len(res), "circles (x, y, r, centre luma)")
    for t in res:
        print(t)


def sprites(path):
    im = np.asarray(Image.open(path).convert("RGB")).astype(np.int32)
    r, g, b = im[..., 0], im[..., 1], im[..., 2]
    green = (g > 150) & (r < 120) & (b < 120)
    fg = ndimage.binary_opening(~green, iterations=2)
    lab, _ = ndimage.label(fg)
    n = 0
    for i, s in enumerate(ndimage.find_objects(lab)):
        area = int((lab[s] == i + 1).sum())
        if area < 400:
            continue
        n += 1
        print(s[1].start, s[0].start, s[1].stop - s[1].start, s[0].stop - s[0].start, area)
    print(n, "parts (x, y, w, h, area)")


if __name__ == "__main__":
    if len(sys.argv) < 3 or sys.argv[1] not in ("regions", "circles", "sprites"):
        print(__doc__)
        sys.exit(2)
    cmd, p = sys.argv[1], sys.argv[2]
    if cmd == "regions":
        regions(p, int(sys.argv[3]) if len(sys.argv) > 3 else 40)
    elif cmd == "circles":
        circles(p)
    else:
        sprites(p)
