#!/usr/bin/env python3
"""Atrium desktop wallpapers, 3840x2160 PNG (what Zen shows on the monitor).
shadcn neutral; a little grain so the soft light doesn't band."""
import math, os, sys, cairo, numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from shapes import orb, arch_path, font  # noqa: E402
import make_open_ring  # noqa: E402

OUT = os.path.join(HERE, "wallpapers")
W, H = 3840, 2160
BG = (0.039, 0.039, 0.039)


def logo(cr, cx, cy, size, dark=False):
    """The Open ring mark, size px across, centred."""
    cr.save(); cr.translate(cx - size / 2, cy - size / 2); cr.scale(size / 100, size / 100)
    if dark:
        make_open_ring.mark(cr, make_open_ring.BLACK, True)
    else:
        make_open_ring.mark(cr)
    cr.restore()


def glow(cr, x, y, r, alpha, color=(1, 1, 1)):
    g = cairo.RadialGradient(x, y, 0, x, y, r)
    g.add_color_stop_rgba(0, *color, alpha); g.add_color_stop_rgba(1, *color, 0)
    cr.set_source(g); cr.paint()


def dots(cr, step=56, r=2.8, color=(0.15, 0.15, 0.15), fade=None):
    for x in range(step // 2, W, step):
        for y in range(step // 2, H, step):
            a = 1.0 if fade is None else fade(x, y)
            if a <= 0.01: continue
            cr.set_source_rgba(*color, a); cr.arc(x, y, r, 0, 2 * math.pi); cr.fill()


def wordmark(cr, cx, y, size=44, color=(0.45, 0.45, 0.45)):
    font(cr, size, cairo.FONT_WEIGHT_NORMAL, "Geist Mono"); cr.set_source_rgb(*color)
    text = "A T R I U M"
    e = cr.text_extents(text)
    cr.move_to(cx - e.width / 2 - e.x_bearing, y); cr.show_text(text)


def w_dots(cr):  # the dot room, the orb in the middle
    cr.set_source_rgb(*BG); cr.paint()
    cx, cy = W / 2, H / 2
    dots(cr, fade=lambda x, y: max(0.25, 1 - math.hypot(x - cx, y - cy) / 2200))
    glow(cr, cx, cy - 40, 900, 0.06)
    logo(cr, cx, cy - 70, 190)
    wordmark(cr, cx, cy + 110)


def w_hall(cr):  # a hall of arches, the orb at the far end
    cr.set_source_rgb(*BG); cr.paint()
    cx = W / 2
    glow(cr, cx, 1250, 1100, 0.07)
    for i in range(9):
        k = 0.78 ** i
        half, top = 1500 * k, 1250 - 1700 * k
        arch_path(cr, cx - half, top, cx + half, 1250 + 900 * k)
        cr.set_source_rgba(1, 1, 1, 0.05 + 0.06 * (1 - k)); cr.set_line_width(max(2, 6 * k)); cr.stroke()
    orb(cr, cx, 1150, 46)


def w_horizon(cr):  # the dot floor running to the horizon, light rising
    cr.set_source_rgb(*BG); cr.paint()
    hy = 1240
    glow(cr, W / 2, hy, 1600, 0.10)
    cr.rectangle(0, hy, W, H - hy); cr.set_source_rgb(*BG); cr.fill()
    # perspective dot floor
    for row in range(1, 40):
        z = row ** 1.7
        y = hy + 9 * z
        if y > H + 20: break
        spacing = 18 + 4.2 * z
        r = 0.8 + 0.12 * z
        a = min(0.32, 0.04 + 0.012 * row)
        n = int(W / spacing) + 2
        for i in range(-n, n + 1):
            x = W / 2 + i * spacing
            if -20 < x < W + 20:
                cr.set_source_rgba(1, 1, 1, a); cr.arc(x, y, r, 0, 2 * math.pi); cr.fill()
    cr.set_source_rgba(1, 1, 1, 0.22); cr.set_line_width(2)
    cr.move_to(0, hy); cr.line_to(W, hy); cr.stroke()
    cr.save(); cr.rectangle(0, 0, W, hy); cr.clip(); orb(cr, W / 2, hy, 110); cr.restore()


def w_skylight(cr):  # standing in the atrium, looking up at the skylight
    cr.set_source_rgb(*BG); cr.paint()
    cx, cy = W / 2, H / 2
    sw, sh = 1000, 560  # the skylight
    glow(cr, cx, cy, 1500, 0.05)
    cr.set_source_rgba(1, 1, 1, 0.07); cr.set_line_width(3)
    for (ax, ay), (bx, by) in (((0, 0), (cx - sw / 2, cy - sh / 2)), ((W, 0), (cx + sw / 2, cy - sh / 2)),
                               ((0, H), (cx - sw / 2, cy + sh / 2)), ((W, H), (cx + sw / 2, cy + sh / 2))):
        cr.move_to(ax, ay); cr.line_to(bx, by); cr.stroke()
    # floors passing by: rings of the hall
    for k in (0.25, 0.45, 0.65, 0.82):
        w_, h_ = sw + (W - sw) * k, sh + (H - sh) * k
        cr.rectangle(cx - w_ / 2, cy - h_ / 2, w_, h_)
        cr.set_source_rgba(1, 1, 1, 0.035 + 0.03 * k); cr.stroke()
    g = cairo.LinearGradient(0, cy - sh / 2, 0, cy + sh / 2)
    g.add_color_stop_rgb(0, 0.16, 0.16, 0.16); g.add_color_stop_rgb(1, 0.09, 0.09, 0.09)
    cr.rectangle(cx - sw / 2, cy - sh / 2, sw, sh); cr.set_source(g); cr.fill()
    cr.rectangle(cx - sw / 2, cy - sh / 2, sw, sh); cr.set_source_rgba(1, 1, 1, 0.25); cr.stroke()
    orb(cr, cx, cy, 64)


def w_glow(cr):  # just light: a soft white bloom low in the dark
    cr.set_source_rgb(*BG); cr.paint()
    glow(cr, W / 2, H * 1.05, 2100, 0.20)
    glow(cr, W / 2, H * 1.0, 900, 0.10)
    wordmark(cr, W / 2, H - 140, 36, (0.6, 0.6, 0.6))


def w_light(cr):  # the light version: neutral-50 with grey dots
    cr.set_source_rgb(0.98, 0.98, 0.98); cr.paint()
    cx, cy = W / 2, H / 2
    dots(cr, color=(0.80, 0.80, 0.80))
    cr.arc(cx, cy - 70, 120, 0, 2 * math.pi); cr.set_source_rgb(0.98, 0.98, 0.98); cr.fill()
    logo(cr, cx, cy - 70, 190, dark=True)
    wordmark(cr, cx, cy + 110, color=(0.45, 0.45, 0.45))


WALLPAPERS = [("dots", w_dots), ("hall", w_hall), ("horizon", w_horizon),
              ("skylight", w_skylight), ("glow", w_glow), ("light", w_light)]


def grain(surface, amount=3.0):
    buf = np.ndarray((H, surface.get_stride() // 4, 4), np.uint8, surface.get_data())
    noise = np.random.default_rng(7).normal(0, amount, (H, W, 1))
    px = buf[:, :W, :3].astype(np.float32) + noise
    buf[:, :W, :3] = np.clip(px, 0, 255).astype(np.uint8)


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    for name, draw in WALLPAPERS:
        s = cairo.ImageSurface(cairo.FORMAT_RGB24, W, H)
        draw(cairo.Context(s)); s.flush(); grain(s); s.mark_dirty()
        s.write_to_png(os.path.join(OUT, f"Atrium_{name.capitalize()}_3840x2160.png"))
        print(name)
