#!/usr/bin/env python3
"""
Check the model without Resolve.

  - the ends of the transition are the two clips, bit for bit
  - a frame renders the same every time, and the next frame differently
  - Metal agrees with the CPU, with rows stored either way up
  - storing the clips bottom row first, as a host does, changes nothing
  - so does padding the rows or running them backwards through memory

  ../psudo-crt/venv/bin/python tools/check.py
"""

import sys
import tempfile
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import cards  # noqa: E402

W, H = 640, 360
failures = 0


def report(name, ok, detail=""):
    global failures
    failures += 0 if ok else 1
    print(f"{'ok  ' if ok else 'FAIL'}  {name}{'  ' + detail if detail else ''}")


def diff(x, y):
    d = np.abs(x.astype(np.int16) - y.astype(np.int16))
    return d.mean(), d.max(), (d > 2).mean()


def main():
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        a, b = cards.make_inputs(tmp, W, H)
        A, B = cards.read_ppm(a), cards.read_ppm(b)
        o = tmp / "o.ppm"

        for roll in (0, 1, 3):
            for metal in (False, True):
                tag = f"roll={roll} {'metal' if metal else 'cpu'}"
                r0 = cards.render(o, a, b, {"progress": 0, "roll": roll}, metal=metal)
                r1 = cards.render(o, a, b, {"progress": 1, "roll": roll}, metal=metal)
                report(f"start is the outgoing clip ({tag})", np.array_equal(r0, A))
                report(f"end is the incoming clip   ({tag})", np.array_equal(r1, B))

        # settings that put the plateau or the cut right on an end
        edges = [{"cut": 0.5, "hold": 1.0}, {"cut": 0.0, "roll": 0}, {"cut": 1.0, "roll": 0},
                 {"cut": 0.0, "hold": 0.4}, {"cut": 1.0, "hold": 0.4, "roll": 2}]
        for e in edges:
            tag = " ".join(f"{k}={v}" for k, v in e.items())
            for metal in (False, True):
                r0 = cards.render(o, a, b, {**e, "progress": 0}, metal=metal)
                r1 = cards.render(o, a, b, {**e, "progress": 1}, metal=metal)
                report(f"ends are the clips with {tag} ({'metal' if metal else 'cpu'})",
                       np.array_equal(r0, A) and np.array_equal(r1, B))

        mid = {"progress": 0.45, "frame": 12}
        x = cards.render(o, a, b, mid)
        y = cards.render(o, a, b, mid)
        z = cards.render(o, a, b, {**mid, "frame": 13})
        report("same frame renders the same", np.array_equal(x, y))
        report("next frame renders differently", not np.array_equal(x, z))
        report("mid-transition is disturbed", diff(x, A)[0] > 5 and diff(x, B)[0] > 5)

        cases = [
            ("peak", {"progress": 0.5, "frame": 3}),
            ("early", {"progress": 0.2, "frame": 7}),
            ("rolling", {"progress": 0.45, "frame": 9, "roll": 2}),
            ("straight cut", {"progress": 0.55, "frame": 4, "roll": 0}),
            ("everything up", {"progress": 0.5, "frame": 5, "amount": 2, "tear": 300,
                               "bands": 4, "chromaDelay": -30, "seed": 77}),
        ]
        for name, s in cases:
            cpu = cards.render(o, a, b, s)
            for flip in (False, True):
                gpu = cards.render(o, a, b, s, metal=True, flip=flip)
                mean, mx, frac = diff(cpu, gpu)
                # the hash is exact on both; the filters are float sums in a
                # possibly different order, so allow one step of rounding and
                # no more, anywhere
                report(f"metal{' flipped' if flip else ''} matches cpu: {name}",
                       mx <= 1,
                       f"mean {mean:.4f} max {mx} >2: {frac:.5f}")
            flipped = cards.render(o, a, b, s, flip=True)
            report(f"bottom-row-first storage changes nothing: {name}",
                   np.array_equal(cpu, flipped))
            for pad, neg in ((128, False), (0, True), (64, True)):
                strided = cards.render(o, a, b, s, flip=True, pad=pad, negative=neg)
                report(f"row stride {'-' if neg else '+'}{pad} pad changes nothing: {name}",
                       np.array_equal(cpu, strided))

    print("all passed" if failures == 0 else f"{failures} failed")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
