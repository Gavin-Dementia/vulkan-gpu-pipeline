"""Pixel-compare two screenshots taken by run-app.ps1.

Usage:
  python tools/verify/diff-shots.py A.png B.png [--viewport | --box x0,y0,x1,y1]
                                    [--threshold N] [--out diff.png]

--viewport crops to the docked "Viewport" panel at the default 1296x759
window (16,58,920,742), so ImGui text that changes every frame (FPS, GPU
timings) doesn't count as a difference. Prints the number of differing
pixels (any channel > threshold, default 0) and exits 1 if there are any.

Two runs only compare equal if the scene is deterministic: pass
-StartPaused to run-app.ps1 (spin frozen from the first frame) and don't
move the camera / fire between startup and the screenshot.

Needs Pillow (pip install pillow).
"""
import argparse
import sys

from PIL import Image, ImageChops

VIEWPORT_BOX = (16, 58, 920, 742)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("a")
    ap.add_argument("b")
    ap.add_argument("--viewport", action="store_true")
    ap.add_argument("--box")
    ap.add_argument("--threshold", type=int, default=0)
    ap.add_argument("--out")
    args = ap.parse_args()

    a = Image.open(args.a).convert("RGB")
    b = Image.open(args.b).convert("RGB")
    if a.size != b.size:
        print(f"size mismatch: {a.size} vs {b.size}")
        return 2

    box = None
    if args.box:
        box = tuple(int(v) for v in args.box.split(","))
    elif args.viewport:
        box = VIEWPORT_BOX
    if box:
        a, b = a.crop(box), b.crop(box)

    d = ImageChops.difference(a, b)
    px = d.tobytes()
    t = args.threshold
    n = sum(1 for i in range(0, len(px), 3) if max(px[i], px[i + 1], px[i + 2]) > t)
    total = a.size[0] * a.size[1]
    print(f"differing pixels: {n} / {total}  bbox: {d.getbbox()}")

    if args.out:
        # amplify so 1-level differences are visible
        d.point(lambda v: 0 if v <= t else min(255, v * 16)).save(args.out)
        print(f"diff image: {args.out}")
    return 1 if n else 0


if __name__ == "__main__":
    sys.exit(main())
