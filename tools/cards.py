"""Test cards for the tools: two pictures that are easy to tell apart and show
off what the transition does to edges, colour and fine detail. Or real
footage: any two images ffmpeg can read."""

import subprocess
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
CLI = HERE.parent / "build" / "vhs_cli"


def ffmpeg():
    import imageio_ffmpeg
    return imageio_ffmpeg.get_ffmpeg_exe()


def write_ppm(path, img):
    img = np.clip(img * 255.0 + 0.5, 0, 255).astype(np.uint8)
    h, w, _ = img.shape
    Path(path).write_bytes(b"P6\n%d %d\n255\n" % (w, h) + img.tobytes())


def read_ppm(path):
    data = Path(path).read_bytes()
    magic, size, maxv, pixels = data.split(b"\n", 3)
    assert magic == b"P6" and maxv == b"255", path
    w, h = map(int, size.split())
    return np.frombuffer(pixels, np.uint8).reshape(h, w, 3)


def to_ppm(src, path, width, height):
    """Any picture ffmpeg reads, scaled to the frame, as a PPM."""
    subprocess.run([ffmpeg(), "-v", "error", "-y", "-i", str(src), "-frames:v", "1",
                    "-vf", f"scale={width}:{height}", "-pix_fmt", "rgb24", str(path)], check=True)


def bars(w, h):
    """Colour bars over a strip of grey steps and a fine grating."""
    img = np.zeros((h, w, 3), np.float32)
    cols = [(.75, .75, .75), (.75, .75, 0), (0, .75, .75), (0, .75, 0),
            (.75, 0, .75), (.75, 0, 0), (0, 0, .75)]
    top = int(h * 0.62)
    for i, c in enumerate(cols):
        img[:top, i * w // 7:(i + 1) * w // 7] = c
    mid = int(h * 0.72)
    for i in range(8):
        img[top:mid, i * w // 8:(i + 1) * w // 8] = i / 7.0
    x = np.arange(w)[None, :]
    freq = 2 + 40 * (x / w)
    img[mid:, :, :] = (0.5 + 0.5 * np.sin(x * freq * np.pi / w * 8))[..., None]
    return img


def scene(w, h):
    """A warm sky, a sun, hills and a fence: soft gradients and hard edges."""
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    v, u = y / h, x / w
    img = np.zeros((h, w, 3), np.float32)
    img[..., 0] = 0.95 - 0.35 * v
    img[..., 1] = 0.45 + 0.25 * v
    img[..., 2] = 0.35 + 0.45 * v
    sun = ((u - 0.68) * w / h) ** 2 + (v - 0.38) ** 2 < 0.11 ** 2
    img[sun] = (1.0, 0.85, 0.35)
    hill = v > 0.62 + 0.08 * np.sin(u * 7.0) + 0.04 * np.sin(u * 19.0 + 1)
    img[hill] = np.stack([0.10 + 0.1 * v, 0.35 - 0.1 * v, 0.15 + 0 * v], -1)[hill]
    posts = (np.mod(x, w / 16) < w / 160) & (v > 0.55) & (v < 0.8)
    rails = ((np.abs(v - 0.6) < 0.006) | (np.abs(v - 0.7) < 0.006)) & (v < 0.8)
    img[posts | rails] = (0.92, 0.92, 0.88)
    return img


def make_inputs(tmp, width, height, src_from=None, src_to=None):
    a, b = Path(tmp) / "from.ppm", Path(tmp) / "to.ppm"
    if src_from:
        to_ppm(src_from, a, width, height)
    else:
        write_ppm(a, bars(width, height))
    if src_to:
        to_ppm(src_to, b, width, height)
    else:
        write_ppm(b, scene(width, height))
    return a, b


def render(out, a, b, settings=None, metal=False, flip=False, pad=0, negative=False):
    cmd = [str(CLI), "-o", str(out), "--from", str(a), "--to", str(b)]
    if pad:
        cmd += ["--pad", str(pad)]
    if negative:
        cmd.append("--negative-stride")
    if metal:
        cmd.append("--metal")
    if flip:
        cmd.append("--flip")
    cmd += [f"{k}={v}" for k, v in (settings or {}).items()]
    subprocess.run(cmd, check=True)
    return read_ppm(out)
