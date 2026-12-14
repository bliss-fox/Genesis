r"""Measure actual physical pixels in Genesis A2 front and oblique screenshots.

Run from the repo root: .venv\Scripts\python.exe -B scripts/check_viewer_pixels.py
Input is restricted to the 16 picking screenshots and the session's events.jsonl.
No images are written. No logged screen coordinates, hit positions, projected
vertices or masks from the renderer are read for the measurements.
"""
import argparse
from hashlib import sha256
import json
import math
from pathlib import Path

import numpy as np
from PIL import Image
from scipy import ndimage
from scipy.stats import theilslopes


def projection(row):
    # start.json only. From its uncut XY outline [0..160] x [0..60] mm:
    # local origin (80,30,0), fixed pin (60,15,0), near corner (160,60,+5).
    # The upper right survives the cut. World Z is reflected into render coordinates.
    mm = np.array([[-20., -15., 0.], [80., 30., 5.]])
    v = mm * [.001, .001, -.001] - row["eye"]
    f = row["height"] / (2 * math.tan(row["fov"] * .5))
    forward = np.asarray(row["at"])
    right = np.cross(row["up"], forward)
    right /= np.linalg.norm(right)
    up = np.cross(forward, right)
    screen = v @ np.array([right, -up]).T
    return np.array([row["width"],row["height"]]) * .5 + f * screen / (v @ forward)[:,None]


def pin_center(rgb):
    # The amber (idle) or mint (selected) annulus surrounds the cursor.
    # Ignore its interior dot and text by connected-component geometry.
    h,w = rgb.shape[:2]
    r,g,b = rgb.astype(np.int16).transpose(2,0,1)
    amber = (r > 185) & (g > 110) & (r-g > 35) & (g-b > 65)
    mint = (g > 155) & (b > 140) & (g-r > 75) & (b-r > 55)
    labels, _ = ndimage.label(amber | mint)
    candidates = []
    for i,(iy,ix) in enumerate(ndimage.find_objects(labels), start=1):
        dx,dy = ix.stop - ix.start, iy.stop - iy.start
        x,y = (ix.start+ix.stop)/2, (iy.start+iy.stop)/2
        if not (.32*w < x < .68*w and .32*h < y < .68*h):
            continue
        if not (18 <= dx <= 60 and abs(dx - dy) <= 2):
            continue
        mask = labels[iy,ix]==i
        if .15 < mask.mean() < .58 and not mask[dy//2,dx//2]:
            candidates.append([x,y])
    if len(candidates) != 1:
        raise ValueError(f"cannot isolate a unique annulus {candidates}")
    return np.array(candidates[0])


def near_corner(rgb):
    # Fit the two straight edges of the near face independently. Fixed scan
    # bands avoid the HUD and pin label. No predicted location enters the fit.
    pixels = rgb.astype(np.float32)

    def edge(image, start, end, lo, hi, reverse=False):
        rows = np.arange(round(start*len(image)), round(end*len(image)))
        lines = image[rows]
        left = round(lo*lines.shape[1])
        right = round(hi*lines.shape[1])
        d = np.linalg.norm(np.diff(lines[:, left:right], axis=1),axis=2)
        # Scan outwards from the front face. The rim has a second edge
        # whose contrast can exceed the near edge when selection is lit.
        if reverse:
            d = d[:, ::-1]
        peak = ((d >= np.roll(d, 1, axis=1)) & (d > np.roll(d, -1, axis=1))
                & (d > np.maximum(10, .20 * d.max(axis=1, keepdims=True))))
        valid = peak.any(axis=1)
        if valid.mean() < .95:
            raise ValueError("low edge contrast")
        rows = rows[valid]
        index = peak[valid].argmax(axis=1)
        # Pixel i is centered at i+.5, so the edge i -> i+1 is at i+1.
        positions = right - 1 - index if reverse else left + index + 1
        # Require at least 95% support within one pixel.
        slope = theilslopes(positions,rows).slope
        offset = np.median(positions - (rows+.5)*slope)
        if np.mean(np.abs(positions - (rows+.5)*slope - offset) <= 1) < .95:
            raise ValueError(f"unstable edge {positions}")
        return slope, offset

    a,b = edge(pixels, .49, .535, .64, .90)  # x = ay + b
    c,d = edge(pixels.swapaxes(0,1), .59, .69, .18, .40, reverse=True)  # y = cx + d
    return np.linalg.solve([[1,-a],[-c,1]],[b,d])


def fmt(p):
    return f"({p[0]:.3f}, {p[1]:.3f})"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, nargs="?",
                        default=Path(__file__).resolve().parents[1] / "build/m21/evidence/picking")
    path = parser.parse_args().directory
    cameras = []
    last = None
    for line in (path/"events.jsonl").read_bytes().splitlines():
        e = json.loads(line)
        if e["event"] == "present" and e["run"] == 0 and e["time_us"] == 0:
            last = e
        if e["event"] == "pick":
            cameras.append(last)
    files = [path/f"{s}-{v}-{i}.png" for s in ("large","small")
             for v in ("front","oblique") for i in range(4)]
    print("A2 front and oblique, physical client pixels. Pixel centers are (i+.5,j+.5).")
    print("Pin from annulus bounding box. Near top-right corner from two fitted edges.")
    print("Raster locations are estimates with pixel quantization. Limit 2.0 px Euclidean per feature.")
    peaks = np.zeros(2)
    dimensions = set()
    for p, row in zip(files, cameras, strict=True):
        with Image.open(p) as img:
            rgb = np.asarray(img)[:,:,:3]
            size = img.size
        dimensions.add(size)
        if size != (row["width"],row["height"]) or ("front" in p.name) != (row["at"] == [0,0,1]):
            raise ValueError(f"wrong camera or size for {p}")
        expected = projection(row)
        measured = np.array([pin_center(rgb),near_corner(rgb)])
        errors = np.linalg.norm(measured-expected,axis=1)
        peaks = np.maximum(peaks,errors)
        print(p.name,size,f"dpi={row['dpi']}", "sha256="+sha256(p.read_bytes()).hexdigest())
        for i,name in enumerate(["pin","corner"]):
            print(f"  {name:<6} measured {fmt(measured[i])} projected {fmt(expected[i])} error {errors[i]:.4f} px")
    if len(dimensions)!=2:
        raise ValueError("resize missing")
    print(f"Max pin {peaks[0]:.4f} px, corner {peaks[1]:.4f} px")
    if not np.all(peaks<=2.0):
        raise ValueError("physical pixel criterion exceeded")
    print("PASS")


if __name__ == "__main__":
    main()
