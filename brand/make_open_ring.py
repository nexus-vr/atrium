#!/usr/bin/env python3
"""The Atrium logo (Open ring, #09): a ring open to the sky with the orb
rising through the opening. Exports the mark, an app icon, a lockup and
a kit sheet (SVG + PNG)."""
import math, os, cairo
HERE = os.path.dirname(os.path.abspath(__file__))
from shapes import font

OUT = os.path.join(HERE, "open-ring")
WHITE, BLACK = (0.98, 0.98, 0.98), (0.039, 0.039, 0.039)
GAP = 0.45  # radians each side of the top


def orb(cr, x, y, r, dark=False):
    cr.new_path()
    g = cairo.RadialGradient(x - r * .35, y - r * .4, r * .05, x, y, r)
    if dark:
        g.add_color_stop_rgb(0, .42, .42, .42); g.add_color_stop_rgb(1, .04, .04, .04)
    else:
        g.add_color_stop_rgb(0, 1, 1, 1); g.add_color_stop_rgb(.55, .86, .86, .86)
        g.add_color_stop_rgb(1, .45, .45, .45)
    cr.arc(x, y, r, 0, 2 * math.pi); cr.set_source(g); cr.fill()


def mark(cr, color=WHITE, dark_orb=False, bold=False):
    """In a 100x100 box. bold: for 48 px and below (thicker ring, bigger
    orb, wider opening) so the orb still reads."""
    gap, width, r = (0.62, 13, 11) if bold else (GAP, 9, 7)
    cr.new_path()
    cr.arc(50, 54, 34 if bold else 36, -math.pi / 2 + gap, 3 * math.pi / 2 - gap)
    cr.set_source_rgb(*color); cr.set_line_width(width); cr.set_line_cap(cairo.LINE_CAP_ROUND); cr.stroke()
    orb(cr, 50, 18 if bold else 16, r, dark_orb)


def squircle(cr, x, y, s, r):
    cr.new_sub_path(); cr.arc(x + r, y + r, r, math.pi, 1.5 * math.pi)
    cr.arc(x + s - r, y + r, r, 1.5 * math.pi, 2 * math.pi)
    cr.arc(x + s - r, y + s - r, r, 0, .5 * math.pi); cr.arc(x + r, y + s - r, r, .5 * math.pi, math.pi)
    cr.close_path()


def icon(cr, s):
    """App icon: the mark on a neutral-950 rounded square with a faint border."""
    squircle(cr, 0, 0, s, s * .22)
    g = cairo.LinearGradient(0, 0, 0, s)
    g.add_color_stop_rgb(0, .09, .09, .09); g.add_color_stop_rgb(1, .035, .035, .035)
    cr.set_source(g); cr.fill_preserve()
    cr.set_source_rgba(1, 1, 1, .12); cr.set_line_width(max(1, s / 256)); cr.stroke()
    k = .68 if s <= 48 else .6  # small icons: a bigger, bolder mark
    cr.save(); cr.translate(s * (1 - k) / 2, s * (1 - k) / 2); cr.scale(s * k / 100, s * k / 100)
    mark(cr, bold=s <= 48); cr.restore()


def lockup(cr, h, color=WHITE, dark_orb=False):
    """Mark + wordmark on one line, h tall. Returns the width."""
    cr.save(); cr.scale(h / 100, h / 100); mark(cr, color, dark_orb); cr.restore()
    font(cr, h * .52, cairo.FONT_WEIGHT_BOLD); cr.set_source_rgb(*color)
    cr.move_to(h * 1.12, h * .70); cr.show_text("atrium")
    return h * 1.12 + cr.text_extents("atrium").x_advance


def svg(path, w, h, draw):
    s = cairo.SVGSurface(path, w, h); draw(cairo.Context(s)); s.finish()


def png(path, w, h, draw):
    s = cairo.ImageSurface(cairo.FORMAT_ARGB32, w, h); draw(cairo.Context(s)); s.write_to_png(path)


def kit(cr):
    W, H = 2200, 1400
    cr.set_source_rgb(*BLACK); cr.paint()
    font(cr, 44, cairo.FONT_WEIGHT_BOLD); cr.set_source_rgb(*WHITE)
    cr.move_to(120, 110); cr.show_text("Atrium — logo: Open ring")
    font(cr, 22, cairo.FONT_WEIGHT_NORMAL); cr.set_source_rgb(.45, .45, .45)
    cr.move_to(120, 150); cr.show_text("A ring open to the sky; the orb (Atrium) rises through the opening.")
    # 1 the mark, big, on black
    cr.save(); cr.translate(120, 220); cr.scale(5, 5); mark(cr); cr.restore()
    # 2 on white
    cr.rectangle(700, 220, 500, 500); cr.set_source_rgb(*WHITE); cr.fill()
    cr.save(); cr.translate(750, 270); cr.scale(4, 4); mark(cr, BLACK, True); cr.restore()
    # 3 app icon at sizes
    x = 1300
    for s in (400, 160, 96, 48):
        cr.save(); cr.translate(x, 220 + (400 - s)); icon(cr, s); cr.restore(); x += s + 40
    # 4 lockups
    cr.save(); cr.translate(120, 850); lockup(cr, 160); cr.restore()
    cr.rectangle(1150, 820, 930, 230); cr.set_source_rgb(*WHITE); cr.fill()
    cr.save(); cr.translate(1220, 855); lockup(cr, 160, BLACK, True); cr.restore()
    # 5 small sizes: does it hold at favicon size?
    font(cr, 20, cairo.FONT_WEIGHT_NORMAL, "Geist Mono"); cr.set_source_rgb(.45, .45, .45)
    cr.move_to(120, 1150); cr.show_text("64 / 32 / 16 px")
    x = 120
    for s in (64, 32, 16):
        cr.save(); cr.translate(x, 1180); cr.scale(s / 100, s / 100); mark(cr, bold=s <= 48); cr.restore(); x += s + 40
    # palette
    for i, (hexv, rgb) in enumerate((("#0a0a0a", BLACK), ("#262626", (.149, .149, .149)),
                                     ("#a3a3a3", (.64, .64, .64)), ("#fafafa", WHITE))):
        cr.rectangle(1150 + i * 240, 1160, 200, 90); cr.set_source_rgb(*rgb); cr.fill_preserve()
        cr.set_source_rgb(.149, .149, .149); cr.set_line_width(2); cr.stroke()
        font(cr, 20, cairo.FONT_WEIGHT_NORMAL, "Geist Mono"); cr.set_source_rgb(.64, .64, .64)
        cr.move_to(1150 + i * 240, 1285); cr.show_text(hexv)
    return W, H


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    svg(f"{OUT}/atrium-mark.svg", 512, 512, lambda cr: (cr.scale(5.12, 5.12), mark(cr)))
    svg(f"{OUT}/atrium-mark-black.svg", 512, 512, lambda cr: (cr.scale(5.12, 5.12), mark(cr, BLACK, True)))
    svg(f"{OUT}/atrium-icon.svg", 512, 512, lambda cr: icon(cr, 512))
    for s in (16, 24, 32, 48, 64, 128, 256, 512, 1024):
        png(f"{OUT}/atrium-icon-{s}.png", s, s, lambda cr, s=s: icon(cr, s))
    svg(f"{OUT}/atrium-lockup.svg", 900, 200, lambda cr: (cr.translate(20, 20), lockup(cr, 160)))
    svg(f"{OUT}/atrium-lockup-black.svg", 900, 200, lambda cr: (cr.translate(20, 20), lockup(cr, 160, BLACK, True)))
    svg(f"{OUT}/atrium-logo-kit.svg", 2200, 1400, kit)
    png(f"{OUT}/atrium-logo-kit.png", 2200, 1400, kit)
    # the Quest app (zen-mirror) launcher icon
    res = os.path.join(HERE, "..", "zen-mirror", "app", "src", "main", "res")
    for d, s in (("mdpi", 48), ("hdpi", 72), ("xhdpi", 96), ("xxhdpi", 144), ("xxxhdpi", 192)):
        os.makedirs(f"{res}/mipmap-{d}", exist_ok=True)
        png(f"{res}/mipmap-{d}/ic_launcher.png", s, s, lambda cr, s=s: icon(cr, s))
    # desktop icons (freedesktop hicolor theme)
    icons = os.path.expanduser("~/.local/share/icons/hicolor")
    for s in (16, 24, 32, 48, 64, 128, 256, 512):
        os.makedirs(f"{icons}/{s}x{s}/apps", exist_ok=True)
        png(f"{icons}/{s}x{s}/apps/dev.atrium.Atrium.png", s, s, lambda cr, s=s: icon(cr, s))
    os.makedirs(f"{icons}/scalable/apps", exist_ok=True)
    svg(f"{icons}/scalable/apps/dev.atrium.Atrium.svg", 512, 512, lambda cr: icon(cr, 512))
    print("->", OUT)
