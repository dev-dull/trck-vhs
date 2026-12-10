# trck-vhs

A transition for DaVinci Resolve that cuts between two clips the way a VHS
deck would if its tracking were going: noise bars drift up the screen, lines
tear sideways, the top of the picture flags, colour smears and drains, and the
picture rolls over the black blanking bar. The next clip comes in from above
the bar. Then the tracking settles and the new clip plays clean.

It is the analogue counterpart of a block-glitch transition. Nothing here is
a compression artefact. Every disturbance is something a tape and a pair of
video heads really do.

An OpenFX plugin in C++ with a Metal compute kernel, so it plays back live and
every control is in the Inspector. macOS on Apple silicon, built against the
OpenFX SDK that Resolve installs. Built the same way as
[psudo-crt](../psudo-crt/resolve).

## Build and install

Needs the Xcode command-line tools and DaVinci Resolve (for its SDK).

```sh
make                 # build/TrckVhs.ofx.bundle and build/vhs_cli
make test            # optional: check the model, CPU and Metal
sudo make install    # copies the bundle to /Library/OFX/Plugins
```

Restart Resolve. The transition is listed as **trck-vhs** under Video
Transitions > OpenFX in the Effects Library. Drag it onto a cut like any other
transition.

`sudo make install` will not replace a bundle that is already there; after a
rebuild use `sudo make install FORCE=1`. `sudo make uninstall` removes it.

The build is signed ad hoc, which is enough for the Mac that built it.

## How it plays out

Everything is driven by one envelope. It is 0 at both ends of the transition,
so the first and last frames are the clips untouched. It rises to 1 at the
**Cut Point** and holds there for **Hold**. The cut happens in the worst of
it.

With **Roll** at 1 (the default), the picture slips one whole frame during
**Roll Time**. The blanking bar comes down the screen and the incoming clip
rides in above it, so the roll *is* the cut. With Roll at 2 to 4 it rolls
through more frames, and the outgoing clip comes round again before the new
one arrives. With Roll at 0 there is no roll, and the clip changes on a single
frame at the cut point, hidden under the noise.

Length matters more than with most transitions. Around 20 to 30 frames gives
a roll you can follow. Under 10 frames it reads as a lurch.

## Controls

| Group | Control | What it does |
|---|---|---|
| Transition | Cut Point, Hold, Amount | Where the peak is, how long it lasts, and how hard everything is pushed. |
| | Roll, Roll Time, Blanking Bar | The vertical roll that carries the cut. |
| Tracking | Bands, Band Height, Band Drift | The noise bars: how many, how tall at the peak (they narrow as it eases off), how far they travel. |
| | Tear, Band Snow, Streaks | What happens inside a bar: lines pulled sideways, picture replaced by noise, white streaks. |
| Timebase | Tape Lines, Line Jitter | Line-to-line wobble, in whole tape lines. |
| | Vertical Jitter | The picture bouncing from frame to frame. |
| | Flagging, Head Switching | The skew at the top of the frame and the noisy strip along the bottom. |
| Signal | Luma Softness, Chroma Softness, Chroma Delay | VHS's narrow bandwidth: soft picture, softer colour, and the colour lagging to the right. |
| | Chroma Loss, Chroma Noise, Snow, Dropouts | Colour draining out, false-colour smears, noise, white dropout streaks. |
| | Seed | Another pattern of noise and bar placement. |

Distances are in **pixels at 1080p** and scale with the frame, so a proxy, an
HD timeline and a UHD timeline look the same. The noise changes every frame
and is a hash of the frame number, so a render comes out the same every time.

## Without Resolve

Resolve only rescans its plugins when it starts, so most changes are easier to
make and check from the command line:

```sh
make preview                                   # test cards
../psudo-crt/venv/bin/python tools/preview.py --from a.png --to b.png roll=0 tear=150
```

That writes `preview/sheet.png` (twelve stills across the transition) and
`preview/transition.mp4`. Any VhsSettings field can be set as `key=value`.
The Python tools use the venv from psudo-crt (numpy and imageio-ffmpeg); set
`PYTHON=` for `make` to use another.

`make test` checks four things:

- the ends of the transition are the two clips, bit for bit
- a frame renders the same every time
- Metal agrees with the CPU
- storing the clips bottom row first, as a host does, changes nothing
- so does padding the rows or running them backwards through memory, which a
  host may do on the CPU path

## How it is put together

| File | What it is |
|---|---|
| `src/VhsCore.h` | The model, per pixel. Compiled as C++ and, unchanged, as Metal Shading Language, so both back ends run the same arithmetic. |
| `src/VhsSettings.h` | The controls, the envelope, and their reduction to the block the kernel reads. |
| `src/VhsCpu.h` | The whole frame on the CPU: the reference, and the fallback. |
| `src/VhsKernels.metal`, `src/MetalKernels.mm` | The GPU side. One pass, because every pixel only reads the two clips. |
| `src/TrckVhsPlugin.cpp` | The OpenFX side: transition context, parameters, clips, render. The controls are tables at the top; add a row to add a control. |
| `tools/vhs_cli.cpp` | Renders one frame from two PPMs, on either back end. |
| `tools/check.py`, `tools/preview.py`, `tools/cards.py` | The tests, the preview, and the test cards both use. |

## Colour management

The maths assumes display-referred, gamma-encoded pictures, as on an ordinary
Rec.709 timeline. Output alpha is always 1.

## If something goes wrong

The plugin logs its first few renders, and any Metal failure, to the system
log:

```sh
log show --last 5m --predicate 'eventMessage CONTAINS "trck-vhs"'
```

If Resolve does not list the transition after a restart, delete
`~/Library/Application Support/Blackmagic Design/DaVinci Resolve/OFXPluginCacheV2.xml`
and start it again. That file is Resolve's cache of the plugin scan.
