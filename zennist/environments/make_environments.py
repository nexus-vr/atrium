#!/usr/bin/env python3
"""Atrium's environments: the room around you in the headset.

Writes, for each environment, <name>/env.toml (the floor and a fallback
gradient) and, when it has one, <name>/sky.jpg: an equirectangular picture,
4096 x 2048, sRGB. Straight ahead (-z) is the middle of the picture, its top
is overhead (see zennist's shaders/sky.frag). Then renders previews/<name>.jpg
(a view from where you sit, looking a little down, with one window for
scale) and previews/sheet.jpg.

  python3 make_environments.py            # all
  python3 make_environments.py nocturne   # some
  python3 make_environments.py --previews # previews only
"""

import math
import os
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
W, H = 4096, 2048
RNG_SEED = 7

# ---------------------------------------------------------------- helpers


def hexrgb(h):
    h = h.lstrip("#")
    return np.array([int(h[i:i + 2], 16) for i in (0, 2, 4)], np.float32)


def grids():
    """Elevation and azimuth (degrees) of every pixel's centre: (H,1), (1,W).
    Azimuth 0 is straight ahead, + to the right."""
    v = (np.arange(H, dtype=np.float32) + 0.5) / H
    u = (np.arange(W, dtype=np.float32) + 0.5) / W
    elev = (90.0 - v * 180.0)[:, None]
    azim = ((u - 0.5) * 360.0)[None, :]
    return elev, azim


def smoothstep(a, b, x):
    t = np.clip((x - a) / (b - a), 0.0, 1.0)
    return t * t * (3 - 2 * t)


def value_noise(cells_x, cells_y, seed, rows=None):
    """Smooth value noise over the picture, wrapping around; cells_x cells
    across 360 degrees, cells_y across 180. rows: only these rows (a slice)."""
    rng = np.random.default_rng(seed)
    g = rng.random((cells_y + 2, cells_x), dtype=np.float32)
    v = (np.arange(H, dtype=np.float32) + 0.5) / H
    if rows is not None:
        v = v[rows]
    u = (np.arange(W, dtype=np.float32) + 0.5) / W
    x = u * cells_x
    y = v * cells_y
    i0 = np.floor(x).astype(np.int64)
    j0 = np.floor(y).astype(np.int64)
    fx = x - i0
    fy = y - j0
    sx = (fx * fx * (3 - 2 * fx))[None, :]
    sy = (fy * fy * (3 - 2 * fy))[:, None]
    i0 %= cells_x
    i1 = (i0 + 1) % cells_x
    j1 = j0 + 1
    a = g[j0[:, None], i0[None, :]]
    b = g[j0[:, None], i1[None, :]]
    c = g[j1[:, None], i0[None, :]]
    d = g[j1[:, None], i1[None, :]]
    return (a + (b - a) * sx) + ((c + (d - c) * sx) - (a + (b - a) * sx)) * sy


def fbm(cells_x, cells_y, seed, octaves=4, rows=None):
    total = 0.0
    amp = 0.5
    norm = 0.0
    for o in range(octaves):
        total = total + amp * value_noise(
            cells_x * 2 ** o, cells_y * 2 ** o, seed + o * 101, rows)
        norm += amp
        amp *= 0.5
    return total / norm


def ridge_1d(cells, seed, octaves=5):
    """A wrapping 1-D fractal line over the azimuth, 0..1, shape (1, W)."""
    rng = np.random.default_rng(seed)
    u = (np.arange(W, dtype=np.float32) + 0.5) / W
    out = np.zeros(W, np.float32)
    amp, norm = 0.5, 0.0
    for o in range(octaves):
        n = cells * 2 ** o
        g = rng.random(n, dtype=np.float32)
        x = u * n
        i0 = np.floor(x).astype(np.int64) % n
        f = x - np.floor(x)
        s = f * f * (3 - 2 * f)
        out += amp * (g[i0] + (g[(i0 + 1) % n] - g[i0]) * s)
        norm += amp
        amp *= 0.5
    return (out / norm)[None, :]


def lobe(azim, centre, width):
    """A soft bump around an azimuth (degrees), wrapping."""
    d = (azim - centre + 180.0) % 360.0 - 180.0
    return np.exp(-0.5 * (d / width) ** 2)


def gradient(elev, stops):
    """stops: [(elevation, '#rrggbb'), ...] ascending; smooth between."""
    out = np.zeros((elev.shape[0], 1, 3), np.float32)
    e = elev[:, 0]
    out[:, 0] = hexrgb(stops[0][1])
    for (e0, c0), (e1, c1) in zip(stops, stops[1:]):
        t = smoothstep(e0, e1, e)[:, None]
        mask = (e >= e0)[:, None]
        mixed = hexrgb(c0) * (1 - t) + hexrgb(c1) * t
        out[:, 0] = np.where(mask, mixed, out[:, 0])
    return np.broadcast_to(out, (elev.shape[0], W, 3)).copy()


def stars(img, count, seed, min_elev=6.0, bright=(40, 120), size=0.55,
          tint=(1.0, 1.0, 1.0), band=None):
    """Adds faint stars (lighten blend). band: (tilt, width) - more of them
    along a tilted great circle, like a faint galaxy."""
    rng = np.random.default_rng(seed)
    placed = 0
    while placed < count:
        z = rng.uniform(math.sin(math.radians(min_elev)), 1.0)
        az = rng.uniform(-180, 180)
        el = math.degrees(math.asin(z))
        if band is not None:
            tilt, width = band
            along = el - tilt * math.sin(math.radians(az))
            if rng.random() > 0.35 + 0.65 * math.exp(-0.5 * (along / width) ** 2):
                continue
        b = bright[0] + (bright[1] - bright[0]) * rng.random() ** 3.0
        x = (az / 360.0 + 0.5) * W
        y = (90.0 - el) / 180.0 * H
        stretch = 1.0 / max(math.cos(math.radians(el)), 0.15)
        r = 3
        x0, y0 = int(x) - int(r * stretch) - 1, int(y) - r
        xs = np.arange(x0, x0 + int(2 * r * stretch) + 3)
        ys = np.arange(y0, y0 + 2 * r + 2)
        dx = (xs + 0.5 - x) / stretch
        dy = ys + 0.5 - y
        s = size * (0.8 + 0.6 * rng.random())
        k = np.exp(-(dy[:, None] ** 2 + dx[None, :] ** 2) / (2 * s * s))
        col = np.array(tint, np.float32) * b
        yy = np.clip(ys, 0, H - 1)
        xx = xs % W
        patch = img[yy[:, None], xx[None, :]]
        img[yy[:, None], xx[None, :]] = np.maximum(patch, k[..., None] * col)
        placed += 1


def save_sky(name, img):
    rng = np.random.default_rng(1)
    dither = rng.random(img.shape[:2], dtype=np.float32) + rng.random(
        img.shape[:2], dtype=np.float32) - 1.0  # triangular, +-1
    out = np.clip(img + dither[..., None] * 0.6, 0, 255).astype(np.uint8)
    os.makedirs(os.path.join(HERE, name), exist_ok=True)
    path = os.path.join(HERE, name, "sky.jpg")
    Image.fromarray(out, "RGB").save(path, quality=93, subsampling=0,
                                     optimize=True)
    return path


def write_env(name, title, description, ui, sky, floor):
    os.makedirs(os.path.join(HERE, name), exist_ok=True)
    lines = [f'title = "{title}"', f'description = "{description}"',
             f'ui = "{ui}"', "", "[sky]"]
    for k, v in sky.items():
        lines.append(f'{k} = "{v}"' if isinstance(v, str) else f"{k} = {v}")
    lines += ["", "[floor]"]
    for k, v in floor.items():
        lines.append(f'{k} = "{v}"' if isinstance(v, str) else f"{k} = {v}")
    with open(os.path.join(HERE, name, "env.toml"), "w") as f:
        f.write("\n".join(lines) + "\n")


VANTA_FLOOR = {"style": "dots", "base": "#0a0a0a", "mark": "#262626",
               "spacing": 0.125, "size": 0.009, "fade_start": 1.2,
               "fade_end": 3.0, "edge": "#2b2b2b"}

# ---------------------------------------------------------------- designs


def make_vanta():
    write_env("vanta", "Vanta", "Black studio: near-black overhead, a soft lift "
              "at the horizon, a dotted floor. The original.", "dark",
              {"zenith": "#000000", "horizon": "#171717", "below": "#0a0a0a"},
              VANTA_FLOOR)


def make_chalk():
    write_env("chalk", "Chalk", "Soft light studio in warm stone greys, matte "
              "and easy on the eyes.", "light",
              {"zenith": "#bdbab6", "horizon": "#d3d0cc", "below": "#c9c6c2"},
              {"style": "dots", "base": "#cac7c3", "mark": "#b2aeaa",
               "spacing": 0.125, "size": 0.009, "fade_start": 1.2,
               "fade_end": 3.0, "edge": "#b5b1ad"})


def make_grid():
    write_env("grid", "Grid", "Dark slate studio over a fine line grid.",
              "dark",
              {"zenith": "#040405", "horizon": "#15161a", "below": "#0b0b0d"},
              {"style": "grid", "base": "#0b0b0d", "mark": "#2a2b31",
               "spacing": 0.5, "size": 0.0035, "fade_start": 0.8,
               "fade_end": 3.0, "edge": "#2a2b31"})


def make_nocturne():
    """A deep blue-grey night: sparse faint stars, a misty band along a far
    horizon, a lilac-grey glow on one side and a cool teal one on the
    other, dusky ground falling away into the dark floor."""
    elev, azim = grids()
    img = gradient(elev, [(-90, "#0b0b0b"), (-18, "#0c0c0d"),
                          (-12, "#111013"), (-5, "#1d1b20"), (-1.0, "#2e2b33"),
                          (0, "#232127"),
                          (2.5, "#1d1c21"), (6, "#18181d"), (12, "#111117"),
                          (22, "#0f1017"), (36, "#0c0e14"), (60, "#0a0b10"),
                          (90, "#090a0e")])
    e = elev  # (H,1)
    # mist: a band hugging the horizon, thicker in places, streaked sideways
    rows = slice(int(H * 0.38), int(H * 0.56))  # about +22 .. -11 degrees
    streak = fbm(18, 260, 11, octaves=5, rows=rows)  # long horizontal wisps
    lumps = fbm(7, 40, 23, octaves=3, rows=rows)
    er = e[rows]
    side_lilac = lobe(azim, 50, 26) + 0.55 * lobe(azim, -150, 28)
    side_teal = lobe(azim, -40, 20) + 0.6 * lobe(azim, 150, 26) + \
        0.35 * lobe(azim, 78, 12)
    # the glow climbs higher where it is strongest
    reach = 3.0 + 6.0 * side_lilac + 2.5 * side_teal
    above = np.exp(-np.clip(er, 0, None) / reach) * (er > -0.6)
    hug = np.exp(-np.clip(-er, 0, None) / 1.4) * (er <= -0.6) * 0.8
    shape = (above + hug)
    strength = 0.22 + 1.0 * side_lilac + 0.85 * side_teal
    wisps = 0.62 + 0.6 * (streak - 0.5) + 0.7 * (lumps - 0.5)
    mist = np.clip(shape * strength * np.clip(wisps, 0.15, 1.6), 0, 1.6)
    lilac = hexrgb("#575a6c")
    teal = hexrgb("#2d5550")
    tw = np.clip(side_teal / (side_teal + side_lilac + 0.35), 0, 1)[..., None]
    mist_col = lilac * (1 - tw) + teal * tw
    base = img[rows]
    img[rows] = base + (mist_col - base) * np.clip(mist[..., None] * 0.62, 0, 0.85)
    # a faint thin bright line right at the far horizon on the glowing side
    line = np.exp(-0.5 * (er / 0.35) ** 2) * (0.25 + side_lilac * 0.6)
    img[rows] = np.maximum(img[rows], hexrgb("#3c3d45") * line[..., None])
    stars(img, 170, 5, min_elev=7, bright=(55, 150), size=0.62,
          tint=(0.92, 0.95, 1.0))
    save_sky("nocturne", img)
    write_env("nocturne", "Nocturne", "Deep blue-grey night with sparse stars, "
              "mist along a far horizon and a cool glow either side.", "dark",
              {"image": "sky.jpg", "zenith": "#090a0e", "horizon": "#1e1d22",
               "below": "#0c0c0d"},
              VANTA_FLOOR)


def make_starfield():
    elev, azim = grids()
    img = gradient(elev, [(-90, "#0a0a0a"), (-10, "#0b0b0b"), (0, "#171717"),
                          (8, "#0e0e0f"), (30, "#050506"), (90, "#000000")])
    stars(img, 1300, 9, min_elev=4, bright=(40, 125), size=0.6,
          band=(35, 12))
    stars(img, 70, 19, min_elev=10, bright=(120, 210), size=0.7,
          tint=(0.95, 0.97, 1.0))
    save_sky("starfield", img)
    write_env("starfield", "Starfield", "Vanta's black with a quiet field of "
              "stars and the faintest band of a galaxy.", "dark",
              {"image": "sky.jpg", "zenith": "#000000", "horizon": "#171717",
               "below": "#0a0a0a"}, VANTA_FLOOR)


def make_dusk():
    elev, azim = grids()
    img = gradient(elev, [(-90, "#0b0a0a"), (-10, "#0c0b0b"), (-2, "#171313"),
                          (0, "#221b19"), (4, "#1d1919"), (10, "#141317"),
                          (25, "#0b0b0e"), (90, "#060609")])
    e = elev
    warm = lobe(azim, 25, 55) * 0.85 + 0.15
    band = np.exp(-np.clip(e, 0, None) / 6.5) * smoothstep(-2.5, 0.5, e)
    glow = (band * warm)[..., None]
    img = img + (hexrgb("#4a3229") - img) * np.clip(glow * 0.5, 0, 0.6)
    rose = (np.exp(-0.5 * ((e - 5.0) / 3.0) ** 2) * lobe(azim, 25, 40))[..., None]
    img = img + (hexrgb("#3b2a33") - img) * np.clip(rose * 0.35, 0, 0.5)
    stars(img, 40, 3, min_elev=18, bright=(30, 70), size=0.45)
    save_sky("dusk", img)
    write_env("dusk", "Dusk", "Dark, with the last warm light low on the "
              "horizon ahead.", "dark",
              {"image": "sky.jpg", "zenith": "#060609", "horizon": "#2a201d",
               "below": "#0c0b0b"},
              {"style": "dots", "base": "#0b0a0a", "mark": "#251f1d",
               "spacing": 0.125, "size": 0.009, "fade_start": 1.2,
               "fade_end": 3.0, "edge": "#2a2422"})


def make_aurora():
    elev, azim = grids()
    img = gradient(elev, [(-90, "#09090a"), (-8, "#0a0b0b"), (0, "#121518"),
                          (8, "#0b0d10"), (35, "#06080a"), (90, "#040507")])
    rows = slice(int(H * 0.22), int(H * 0.47))  # about +50 .. +5 degrees
    er = elev[rows]
    curtains = []
    for k, (col, centre, width, base_e, seed) in enumerate([
            ("#86efac", -15, 55, 14, 31), ("#5eead4", 35, 40, 18, 41),
            ("#c4b5fd", -70, 35, 22, 51)]):
        wave = ridge_1d(5, seed, 4)  # where the curtain's foot sits
        foot = base_e + (wave - 0.5) * 10.0
        h = er - foot  # degrees above the foot
        rise = np.where(h >= 0, np.exp(-h / 9.0), np.exp(h / 0.9))
        rays = fbm(90, 5, seed + 7, octaves=3, rows=rows)  # vertical rays
        rays = 0.7 + 0.55 * (rays - 0.5)
        across = lobe(azim, centre, width)
        a = np.clip(rise * rays * across, 0, 1)[..., None] * 0.17
        img[rows] = img[rows] + (hexrgb(col) - img[rows]) * a
    stars(img, 220, 13, min_elev=8, bright=(25, 80), size=0.45)
    save_sky("aurora", img)
    write_env("aurora", "Aurora", "Dark night with soft pastel curtains of "
              "light ahead: mint, teal and lavender.", "dark",
              {"image": "sky.jpg", "zenith": "#040507", "horizon": "#121518",
               "below": "#0a0b0b"},
              {"style": "dots", "base": "#0a0b0b", "mark": "#20262a",
               "spacing": 0.125, "size": 0.009, "fade_start": 1.2,
               "fade_end": 3.0, "edge": "#252b2f"})


def layered_hills(img, elev, layers, below_col):
    """layers far to near: (colour, base_elev, height, cells, seed, mist)."""
    e = elev
    for col, base, height, cells, seed, mist in layers:
        r = ridge_1d(cells, seed, 6)
        r = (r - r.min()) / (r.max() - r.min())  # use the full height
        top = base + height * (0.22 + 0.78 * r ** 1.35)
        inside = smoothstep(0.08, -0.08, e - top)  # 1 under the ridge line
        # ink-dark at the ridge, dissolving into mist toward the foot
        depth = np.clip((top - e) / max(height * 0.7, 0.5), 0, 1)
        fog = np.clip(depth * 1.25 - 0.1, 0, 1) * mist
        c = hexrgb(col)
        layer = c[None, None, :] * (1 - fog[..., None]) + \
            hexrgb(below_col) * fog[..., None]
        img[:] = img * (1 - inside[..., None]) + layer * inside[..., None]
    return img


def make_ink():
    elev, azim = grids()
    img = gradient(elev, [(-90, "#c9c4bd"), (-6, "#ccc7c0"), (0, "#dad6cf"),
                          (10, "#d6d2cb"), (40, "#cbc7c1"), (90, "#c2beb8")])
    layered_hills(img, elev, [
        ("#b7b3ad", -0.5, 14.0, 3, 61, 0.92),
        ("#9e9a94", -0.5, 9.5, 4, 71, 0.88),
        ("#7d7974", -0.5, 6.0, 5, 81, 0.85),
        ("#6a6661", -0.5, 3.2, 7, 91, 0.8),
    ], "#d3cec7")
    # the ground below the far hills, paper-like
    e = elev
    g = smoothstep(0.4, -2.2, e)[..., None]
    img = img * (1 - g) + hexrgb("#ccc7c0") * g
    save_sky("ink", img)
    write_env("ink", "Ink", "Warm paper light with ink-wash mountains fading "
              "into mist all around.", "light",
              {"image": "sky.jpg", "zenith": "#c2beb8", "horizon": "#dad6cf",
               "below": "#ccc7c0"},
              {"style": "dots", "base": "#cdc8c1", "mark": "#b6b0a8",
               "spacing": 0.125, "size": 0.009, "fade_start": 1.2,
               "fade_end": 3.0, "edge": "#b9b3ab"})


def make_fog():
    elev, azim = grids()
    img = gradient(elev, [(-90, "#8f8e90"), (-5, "#959496"), (0, "#a7a6a8"),
                          (6, "#a2a1a4"), (30, "#929195"), (90, "#858489")])
    layered_hills(img, elev, [
        ("#959498", -0.4, 8.0, 2, 13, 0.95),
        ("#87868a", -0.4, 5.5, 3, 17, 0.92),
        ("#77767a", -0.4, 3.2, 4, 19, 0.88),
    ], "#a3a2a5")
    e = elev
    g = smoothstep(-0.2, -4.0, e)[..., None]
    img = img * (1 - g) + hexrgb("#959496") * g
    # slow drifting fog in front of everything near the horizon
    rows = slice(int(H * 0.44), int(H * 0.53))
    f = fbm(10, 120, 5, octaves=4, rows=rows)
    er = elev[rows]
    shape = np.exp(-0.5 * (er / 3.5) ** 2)
    a = np.clip((f - 0.35) * 1.6, 0, 1) * shape * 0.55
    img[rows] = img[rows] + (hexrgb("#adacae") - img[rows]) * a[..., None]
    save_sky("fog", img)
    write_env("fog", "Fog", "Mid-grey morning: soft hills dissolving into "
              "drifting fog.", "light",
              {"image": "sky.jpg", "zenith": "#858489", "horizon": "#a7a6a8",
               "below": "#959496"},
              {"style": "dots", "base": "#969597", "mark": "#87868a",
               "spacing": 0.125, "size": 0.009, "fade_start": 1.2,
               "fade_end": 3.0, "edge": "#89888c"})


DESIGNS = {
    "vanta": make_vanta, "chalk": make_chalk, "nocturne": make_nocturne,
    "starfield": make_starfield, "dusk": make_dusk, "aurora": make_aurora,
    "ink": make_ink, "fog": make_fog, "grid": make_grid,
}

# ---------------------------------------------------------------- previews


def read_env(name):
    import tomllib
    with open(os.path.join(HERE, name, "env.toml"), "rb") as f:
        return tomllib.load(f)


@np.errstate(invalid="ignore")
def preview(name, size=(1200, 800), eye=1.25, pitch=-9.0, hfov=100.0):
    env = read_env(name)
    sky, flo = env.get("sky", {}), env.get("floor", {})
    w, h = size
    f = (w / 2) / math.tan(math.radians(hfov / 2))
    xs = (np.arange(w) + 0.5 - w / 2) / f
    ys = -(np.arange(h) + 0.5 - h / 2) / f
    dx = np.broadcast_to(xs[None, :], (h, w))
    dy = np.broadcast_to(ys[:, None], (h, w))
    dz = -np.ones((h, w))
    p = math.radians(pitch)
    # pitch the direction (x, y, z) about the x axis
    ry = dy * math.cos(p) + (-dz) * math.sin(p)
    rz = dz * math.cos(p) + dy * math.sin(p)
    n = np.sqrt(dx * dx + ry * ry + rz * rz)
    d = np.stack([dx / n, ry / n, rz / n], -1)

    # the sky
    if "image" in sky:
        pic = np.asarray(Image.open(os.path.join(HERE, name, sky["image"]))
                         .convert("RGB"), np.float32)
        u = np.arctan2(d[..., 0], -d[..., 2]) / (2 * math.pi) + 0.5
        v = np.arccos(np.clip(d[..., 1], -1, 1)) / math.pi
        px = u * pic.shape[1] - 0.5
        py = np.clip(v * pic.shape[0] - 0.5, 0, pic.shape[0] - 1.001)
        x0 = np.floor(px).astype(int)
        y0 = np.floor(py).astype(int)
        fx = (px - x0)[..., None]
        fy = (py - y0)[..., None]
        x0 %= pic.shape[1]
        x1 = (x0 + 1) % pic.shape[1]
        y1 = np.minimum(y0 + 1, pic.shape[0] - 1)
        col = (pic[y0, x0] * (1 - fx) + pic[y0, x1] * fx) * (1 - fy) + \
              (pic[y1, x0] * (1 - fx) + pic[y1, x1] * fx) * fy
    else:
        y = d[..., 1:2]
        zen, hor, bel = (hexrgb(sky[k]) for k in ("zenith", "horizon", "below"))
        up = smoothstep(0.0, 0.45, y)
        dn = smoothstep(0.0, 0.25, -y)
        col = np.where(y >= 0, hor * (1 - up) + zen * up,
                       hor * (1 - dn) + bel * dn)

    # the floor, out to 3 m, and its rim
    t = np.where(d[..., 1] < -1e-6, eye / -d[..., 1], np.inf)
    hx = d[..., 0] * t
    hz = d[..., 2] * t
    r = np.sqrt(hx * hx + hz * hz)
    on_floor = r <= 3.0
    base, mark = hexrgb(flo.get("base", "#0a0a0a")), hexrgb(flo.get("mark", "#262626"))
    spacing = flo.get("spacing", 0.125)
    sz = flo.get("size", 0.009)
    style = flo.get("style", "dots")
    pixel = (t / f)  # metres per pixel, roughly, for anti-aliasing
    if style == "dots":
        cx = (hx / spacing) % 1.0 - 0.5
        cz = (hz / spacing) % 1.0 - 0.5
        dist = np.sqrt(cx * cx + cz * cz) * spacing
    elif style == "grid":
        gx = np.abs((hx / spacing + 0.5) % 1.0 - 0.5) * spacing
        gz = np.abs((hz / spacing + 0.5) % 1.0 - 0.5) * spacing
        dist = np.minimum(gx, gz)
    else:
        dist = np.full_like(r, 1e9)
    blur = np.maximum(pixel * 1.2, 1e-4)
    m = 1.0 - smoothstep(sz - blur, sz + blur, dist)
    fade = 1.0 - smoothstep(flo.get("fade_start", 1.2), flo.get("fade_end", 3.0), r)
    fcol = base + (mark - base) * (m * fade)[..., None]
    rim = (r > 2.85) & on_floor
    fcol = np.where(rim[..., None], hexrgb(flo.get("edge", "#2b2b2b")), fcol)
    col = np.where(on_floor[..., None], fcol, col)

    im = Image.fromarray(np.clip(col, 0, 255).astype(np.uint8), "RGB")
    # one window, for scale and to judge contrast (see-through dark glass)
    light = env.get("ui") == "light"
    ov = Image.new("RGBA", im.size, (0, 0, 0, 0))
    dr = ImageDraw.Draw(ov)
    box = (w * 0.28, h * 0.12, w * 0.72, h * 0.58)
    fill = (250, 250, 249, 214) if light else (10, 10, 10, 199)
    border = (214, 211, 209, 255) if light else (38, 38, 38, 255)
    dr.rounded_rectangle(box, radius=14, fill=fill, outline=border, width=2)
    ink = (41, 37, 36, 255) if light else (250, 250, 250, 255)
    dim = (120, 113, 108, 255) if light else (163, 163, 163, 255)
    try:
        font = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", 18)
        small = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", 13)
    except OSError:
        font = small = ImageFont.load_default()
    dr.text((box[0] + 24, box[1] + 22), env.get("title", name), fill=ink, font=font)
    words = env.get("description", "")
    y = box[1] + 58
    line = ""
    for word in words.split():
        if len(line) + len(word) > 52:
            dr.text((box[0] + 24, y), line, fill=dim, font=small)
            y += 20
            line = ""
        line += word + " "
    dr.text((box[0] + 24, y), line, fill=dim, font=small)
    for i in range(5):
        yy = box[1] + 140 + i * 22
        dr.rounded_rectangle((box[0] + 24, yy, box[0] + 24 + (300 - i * 37) % 420 + 80, yy + 8),
                             radius=4, fill=dim[:3] + (90,))
    im = Image.alpha_composite(im.convert("RGBA"), ov).convert("RGB")
    os.makedirs(os.path.join(HERE, "previews"), exist_ok=True)
    out = os.path.join(HERE, "previews", f"{name}.jpg")
    im.save(out, quality=92)
    return out


def sheet(names):
    tiles = [Image.open(os.path.join(HERE, "previews", f"{n}.jpg")) for n in names]
    tw, th = 600, 400
    cols = 3
    rows = (len(tiles) + cols - 1) // cols
    out = Image.new("RGB", (cols * tw + (cols + 1) * 16, rows * (th + 40) + 16), "#0a0a0a")
    dr = ImageDraw.Draw(out)
    try:
        font = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", 20)
    except OSError:
        font = ImageFont.load_default()
    for i, (n, t) in enumerate(zip(names, tiles)):
        x = 16 + (i % cols) * (tw + 16)
        y = 16 + (i // cols) * (th + 40)
        out.paste(t.resize((tw, th), Image.LANCZOS), (x, y))
        dr.text((x, y + th + 8), read_env(n).get("title", n), fill="#fafafa", font=font)
    path = os.path.join(HERE, "previews", "sheet.jpg")
    out.save(path, quality=90)
    return path


if __name__ == "__main__":
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    names = args or list(DESIGNS)
    if "--previews" not in sys.argv:
        for n in names:
            DESIGNS[n]()
            print("made", n)
    for n in names:
        print(preview(n))
    print(sheet(list(DESIGNS)) if not args else "")
