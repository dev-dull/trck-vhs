#!/usr/bin/env python3
"""
Render a whole transition without Resolve: a contact sheet of stills across
it, and an MP4 to watch.

  ../psudo-crt/venv/bin/python tools/preview.py                 # test cards
  ../psudo-crt/venv/bin/python tools/preview.py --from a.png --to b.png
  ../psudo-crt/venv/bin/python tools/preview.py roll=0 tear=150  # any VhsSettings field

Output goes to preview/: sheet.png and transition.mp4.
"""

import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import cards  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("settings", nargs="*", help="key=value, as vhs_cli takes them")
    ap.add_argument("--from", dest="src_from", help="outgoing picture (default: colour bars)")
    ap.add_argument("--to", dest="src_to", help="incoming picture (default: a scene)")
    ap.add_argument("--width", type=int, default=960)
    ap.add_argument("--height", type=int, default=540)
    ap.add_argument("--frames", type=int, default=30, help="length of the transition, in frames")
    ap.add_argument("--fps", type=int, default=30)
    ap.add_argument("--sheet", type=int, default=12, help="stills on the contact sheet")
    ap.add_argument("--out", default=str(ROOT / "preview"))
    args = ap.parse_args()
    if args.width % 2 or args.height % 2:
        ap.error("--width and --height must be even: the MP4 is yuv420p")

    extra = dict(s.split("=", 1) for s in args.settings)
    out = Path(args.out)
    out.mkdir(exist_ok=True)
    ff = cards.ffmpeg()

    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        a, b = cards.make_inputs(tmp, args.width, args.height, args.src_from, args.src_to)

        # half a second of each clip either side, so the cut reads in context
        pad = args.fps // 2
        total = args.frames + 2 * pad
        for i in range(total):
            progress = min(max((i - pad) / max(args.frames - 1, 1), 0.0), 1.0)
            settings = {"progress": f"{progress:.5f}", "frame": i, **extra}
            cards.render(tmp / f"f{i:04d}.ppm", a, b, settings, metal=True)
        subprocess.run([ff, "-v", "error", "-y", "-framerate", str(args.fps),
                        "-i", str(tmp / "f%04d.ppm"), "-pix_fmt", "yuv420p",
                        "-c:v", "libx264", "-crf", "16", str(out / "transition.mp4")], check=True)

        # the sheet: evenly across the transition proper, four to a row
        picks = np.linspace(pad, pad + args.frames - 1, args.sheet).round().astype(int)
        tiles = [cards.read_ppm(tmp / f"f{i:04d}.ppm") for i in picks]
        cols = 4
        rows = (len(tiles) + cols - 1) // cols
        th, tw = tiles[0].shape[:2]
        sheet = np.zeros((rows * th + (rows - 1) * 4, cols * tw + (cols - 1) * 4, 3), np.uint8)
        for k, t in enumerate(tiles):
            r, c = divmod(k, cols)
            sheet[r * (th + 4):r * (th + 4) + th, c * (tw + 4):c * (tw + 4) + tw] = t
        cards.write_ppm(tmp / "sheet.ppm", sheet / 255.0)
        subprocess.run([ff, "-v", "error", "-y", "-i", str(tmp / "sheet.ppm"),
                        str(out / "sheet.png")], check=True)

    print(f"{out / 'sheet.png'}\n{out / 'transition.mp4'}")


if __name__ == "__main__":
    main()
