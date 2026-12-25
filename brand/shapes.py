"""Shapes the logo and wallpaper scripts share."""
import math, cairo


def orb(cr, x, y, r):
    cr.new_path()  # nothing left over from text
    g = cairo.RadialGradient(x - r * .35, y - r * .4, r * .05, x, y, r)
    g.add_color_stop_rgb(0, 1, 1, 1)
    g.add_color_stop_rgb(.55, .86, .86, .86)
    g.add_color_stop_rgb(1, .45, .45, .45)
    cr.arc(x, y, r, 0, 2 * math.pi); cr.set_source(g); cr.fill()


def arch_path(cr, x0, y0, x1, y1):
    """A doorway: straight sides, a half-circle top, open at the bottom."""
    r = (x1 - x0) / 2
    cr.move_to(x0, y1); cr.line_to(x0, y0 + r)
    cr.arc(x0 + r, y0 + r, r, math.pi, 2 * math.pi)
    cr.line_to(x1, y1)


def font(cr, size, weight=cairo.FONT_WEIGHT_BOLD, family="Geist"):
    cr.select_font_face(family, cairo.FONT_SLANT_NORMAL, weight); cr.set_font_size(size)
