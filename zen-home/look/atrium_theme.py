"""Atrium's two looks: Vanta (dark, the original) and Chalk (light).

Everything in the desktop is drawn in one neutral scale, written as Vanta's
colours (the rules for using them: design/ui/GUIDE.md). Chalk is a straight mapping of that scale onto a soft, matte
light grey (never paper white: it sits in front of your eyes in a headset), so
every surface keeps the same structure in both looks: borders stay borders,
the primary button stays the strongest thing on screen, muted text stays muted.

    import atrium_theme
    atrium_theme.current()            # "vanta" or "chalk"
    atrium_theme.css(text)            # Vanta CSS -> the current look
    atrium_theme.use_css(text)        # add it to the display; restyles live
                                      # when the look changes
    atrium_theme.set_current("chalk") # switch (see zen-theme)

The look is one word in ~/.config/zen-desktop/theme. High contrast, text size and
fonts come from GNOME's settings and count for both looks.
"""
import os
import re


THEMES = {
    "vanta": {"title": "Vanta", "dark": True,
              "about": "Near-black and quiet. The original."},
    "chalk": {"title": "Chalk", "dark": False,
              "about": "Soft, matte light grey. Easy on the eyes."},
}
DEFAULT = "vanta"
CONFIG = os.path.expanduser("~/.config/zen-desktop/theme")

# Vanta (shadcn neutral, dark) -> Chalk. Each step of the scale keeps its
# role: backgrounds stay lightest, borders a step darker, text darkest.
CHALK = {
    "#000000": "#d4d1cd",
    "#0a0a0a": "#e4e2df",  # background
    "#111111": "#dfddd9",
    "#171717": "#dad7d3",  # card, secondary surface
    "#1c1c1c": "#d6d3cf",  # hover
    "#1d1d1d": "#f1efec",  # a box or menu on top of windows (RAISED)
    "#262626": "#cac6c1",  # border, secondary button
    "#333333": "#bdb8b2",
    "#404040": "#aea9a2",  # input border, pressed
    "#525252": "#948e87",
    "#737373": "#77716a",  # muted text
    "#a1a1aa": "#5f5a54",
    "#a3a3a3": "#5f5a54",
    "#d4d4d4": "#48423d",  # secondary text, focus ring
    "#e5e5e5": "#443e39",
    "#fafafa": "#2a2622",  # text; the primary button
    "#ffffff": "#171412",
    # red: lighter backgrounds, deeper text
    "#f87171": "#b91c1c",
    "#ef4444": "#dc2626",
    "#991b1b": "#fca5a5",
    "#7f1d1d": "#fecaca",
}
# the same in rgb() channels, for translucent colours
_RGB = {
    (10, 10, 10): (228, 226, 223),
    (23, 23, 23): (218, 215, 211),
    (255, 255, 255): (28, 25, 23),
    (250, 250, 250): (28, 25, 23),
    (212, 212, 216): (61, 57, 53),
    (212, 212, 212): (61, 57, 53),
}

# Boxes and menus lie on top of windows that have the same colours, so they are
# drawn one step up the scale (nearer to the light, in both looks), inside a line
# that can be seen from where you sit. `raised` is for other windows of that kind.
EDGE = {"vanta": "#737373", "chalk": "#857f77"}  # 3 to 1 against what is on both sides
# Near-white on near-black glares in a headset: Vanta's strongest tones, a little softer.
VANTA = {"#fafafa": "#ececea", "#e5e5e5": "#d6d6d3", "#ffffff": "#fafafa"}
RAISED = "window.panel, popover > contents, .raised"
UP = {
    "vanta": {"#0a0a0a": "#1d1d1d", "#111111": "#222222", "#171717": "#262626",
              "#1c1c1c": "#333333", "#262626": "#404040", "#333333": "#4a4a4a",
              "#404040": "#525252", "#525252": "#737373", "#737373": "#a3a3a3"},
    "chalk": {"#0a0a0a": "#f1efec", "#111111": "#ebe8e5", "#171717": "#e4e0dc",
              "#1c1c1c": "#dfdbd7", "#262626": "#d3cfca", "#333333": "#c8c3be",
              "#404040": "#bbb6b0", "#525252": "#948e87", "#737373": "#6b655f"},
}

# High contrast is the same look with nothing faint in it: all text at (nearly) full
# strength, lines that stand out, nothing see-through.
LINES = dict.fromkeys(("#262626", "#333333", "#404040", "#525252", "#737373"), "#a3a3a3")
TEXTS = {"#525252": "#a3a3a3", "#737373": "#d4d4d4", "#a1a1aa": "#e5e5e5", "#a3a3a3": "#e5e5e5",
         "#d4d4d4": "#fafafa"}
_DECLARATION = re.compile(r"((?:@define-color\s+)?([\w-]+)(?::|\s)\s*)([^:;{}]+)(?=[;}])")
_SEPARATOR = re.compile(r"(background-color:\s*)#262626(?=[^{}]*min-(?:width|height): 1px)")
_SEE_THROUGH = re.compile(r"\b(10,? 10,? 10|23,? 23,? 23)(,| /) *[\d.]+(%?)")

_HEX = re.compile(r"#[0-9a-fA-F]{6}\b")
_RGBA = re.compile(r"rgba?\(\s*(\d+)\s*,?\s*(\d+)\s*,?\s*(\d+)\s*([,/])\s*([0-9.]+%?)\s*\)")


def current():
    try:
        with open(CONFIG) as file:
            name = file.read().strip().lower()
    except OSError:
        return DEFAULT
    return name if name in THEMES else DEFAULT


def is_dark(name=None):
    return THEMES[name or current()]["dark"]


def set_current(name):
    if name not in THEMES:
        raise ValueError(f"no look called {name!r} (have: {', '.join(THEMES)})")
    os.makedirs(os.path.dirname(CONFIG), exist_ok=True)
    tmp = CONFIG + ".tmp"
    with open(tmp, "w") as file:
        file.write(name + "\n")
    os.replace(tmp, CONFIG)


def color(hex_color, name=None):
    """One Vanta colour in the current (or named) look."""
    return (VANTA if is_dark(name) else CHALK).get(hex_color.lower(), hex_color)


_ONLY = re.compile(r"/\*@(vanta|chalk)(.*?)@\*/", re.S)


def setting(schema, key, chosen=False):
    """What org.gnome.desktop.SCHEMA says; None if only what you have `chosen`
    counts and you haven't."""
    from gi.repository import Gio
    settings = Gio.Settings.new("org.gnome.desktop." + schema)
    value = settings.get_user_value(key) if chosen else settings.get_value(key)
    return value and value.unpack()


def strong(text):
    """Vanta CSS -> Vanta CSS with high contrast."""
    def declaration(match):
        start, name, value = match.groups()
        steps = LINES if re.search("border|outline|shadow|shade", name) else \
            TEXTS if re.search("(^|fg.)color$", name) else {}
        value = _HEX.sub(lambda m: steps.get(m.group(0).lower(), m.group(0)), value)
        return start + _SEE_THROUGH.sub(
            lambda m: f"{m.group(1)}{m.group(2)} {'100%' if m.group(3) else '1'}", value)
    text = re.sub(r"/\*@contrast(.*?)@\*/", r"\1", text, flags=re.S)  # rules for this alone
    return _DECLARATION.sub(declaration, _SEPARATOR.sub(r"\1#a3a3a3", text))


# A dot's edge fades to its own colour: "transparent" is black, and leaves a dark rim.
_DOT = re.compile(r"(radial-gradient\(circle, )(#[0-9a-fA-F]{6})( [\d.]+px, )transparent")


def css(text, name=None, contrast=None):
    """Vanta CSS in the current (or named) look. Rules written as
    /*@chalk ... @*/ (or /*@vanta ... @*/) apply in that look only."""
    look = name or current()
    text = _ONLY.sub(lambda m: m.group(2) if m.group(1) == look else "", text)
    if setting("a11y.interface", "high-contrast") if contrast is None else contrast:
        text = strong(text)
    if is_dark(look):
        text = _HEX.sub(lambda m: VANTA.get(m.group(0).lower(), m.group(0)), text)
        return _DOT.sub(r"\1\2\3\g<2>00", text)

    def hex_sub(match):
        return CHALK.get(match.group(0).lower(), match.group(0))

    def rgba_sub(match):
        r, g, b, sep, alpha = match.groups()
        key = (int(r), int(g), int(b))
        if key == (0, 0, 0):  # shadows: much softer on a light ground
            if alpha.endswith("%"):
                alpha = f"{float(alpha[:-1]) * 0.35:g}%"
            else:
                alpha = f"{float(alpha) * 0.35:.3g}"
            key = (28, 25, 23)
        elif key in _RGB:
            key = _RGB[key]
        else:
            return match.group(0)
        if sep == "/":
            return f"rgb({key[0]} {key[1]} {key[2]} / {alpha})"
        return f"rgba({key[0]}, {key[1]}, {key[2]}, {alpha})"

    text = _RGBA.sub(rgba_sub, _HEX.sub(hex_sub, text))
    return _DOT.sub(r"\1\2\3\g<2>00", text)


_PIXELS = re.compile(r"(font-size:\s*)([\d.]+)px")


def text_size():
    """How much bigger than designed: the text size from Settings, and the size of the
    font if you chose one."""
    return setting("interface", "text-scaling-factor") * font("font-name", "", 11)[1] / 11


# What more than one of Atrium's own programs shows, on top of the GTK theme's kit
# (theme/gtk/src/gtk-4.0/atrium.css), which has the controls and the names used here.
KIT = """
/* (a shadow nobody can see: letters can reach a pixel above what GTK repaints
   when a text goes, and left their tops behind) */
window { text-shadow: 0 -1px rgba(128, 128, 128, 0.01); }
.menu-item { background: transparent; border: none; box-shadow: none; border-radius: 12px;
  color: #fafafa; padding: 7px 12px; font-size: 14px; font-weight: 400; }
.menu-item:hover, .menu-item:focus-visible { background-color: var(--fill-hover); outline: none; }
.menu-item:active { background-color: var(--fill-press); }
.menu-item.destructive { color: #f87171; }
.menu-item.current { background-color: var(--fill); font-weight: 500; }
.kbd { color: #a3a3a3; font-family: "Geist Mono", monospace; font-size: 13px;
  background-color: transparent; border: 1px solid var(--line-strong); border-radius: 7px; padding: 1px 7px; }
"""


def layered(text, name=None):
    """css(), with the darker half of the scale as variables that are one step up
    inside whatever is RAISED; and text that has the size you set."""
    look = name or current()
    size = text_size()
    text = KIT + text
    text = _PIXELS.sub(lambda m: f"{m.group(1)}{float(m.group(2)) * size:.4g}px", text)
    contrast = setting("a11y.interface", "high-contrast")
    text = strong(text) if contrast else text
    text = _HEX.sub(lambda m: f"var(--step-{m.group(0)[1:].lower()})"
                    if m.group(0).lower() in UP[look] else m.group(0), text)

    def steps(colors):
        return " ".join(f"--step-{step[1:]}: {value};" for step, value in colors.items())
    line = (f"border: 2px solid {color('#a3a3a3', look)};" if contrast else
            f"border: 1.5px solid {EDGE[look]};")
    return (f":root {{ {steps({step: color(step, look) for step in UP[look]})} }}\n"
            f"{RAISED} {{ {steps(UP[look])} }}\n{css(text, look, False)}\n{RAISED} {{ {line} }}\n"
            f"popover > arrow {{ background-color: {UP[look]['#0a0a0a']}; {line} }}\n")


def use_css(text, priority=None):
    """Style this GTK app with `text` (written in Vanta's colours), in the
    current look, and restyle it whenever the look, contrast or text size changes."""
    import gi
    gi.require_version("Gtk", "4.0")
    from gi.repository import Gdk, Gio, Gtk

    display = Gdk.Display.get_default()
    if priority is None:
        priority = Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION
    provider = Gtk.CssProvider()
    settings = Gtk.Settings.get_default()

    def load():
        data = layered(text)
        try:
            provider.load_from_string(data)
        except AttributeError:  # GTK < 4.12
            provider.load_from_data(data.encode())
        settings.props.gtk_xft_dpi = int(96 * 1024 * text_size())  # text without a size of its own

    load()
    Gtk.StyleContext.add_provider_for_display(display, provider, priority)

    def changed(*_):
        load()
        # GTK's own theme (GTK_THEME=shadcn) was rewritten by zen-theme: read
        # it again by naming it afresh
        name = settings.props.gtk_theme_name
        settings.props.gtk_application_prefer_dark_theme = is_dark()
        settings.props.gtk_theme_name = "Adwaita" if name != "Adwaita" else "shadcn"
        settings.props.gtk_theme_name = name

    os.makedirs(os.path.dirname(CONFIG), exist_ok=True)
    monitor = Gio.File.new_for_path(CONFIG).monitor_file(Gio.FileMonitorFlags.NONE, None)
    monitor.connect("changed", lambda _m, _f, _o, event: changed()
                    if event in (Gio.FileMonitorEvent.CHANGES_DONE_HINT,
                                 Gio.FileMonitorEvent.CREATED,
                                 Gio.FileMonitorEvent.MOVED_IN,
                                 Gio.FileMonitorEvent.RENAMED) else None)
    watched = [monitor]
    for schema, keys in (("interface", ("text-scaling-factor", "font-name")),
                         ("a11y.interface", ("high-contrast",))):
        watched.append(Gio.Settings.new("org.gnome.desktop." + schema))
        for key in keys:
            watched[-1].connect("changed::" + key, changed)
    provider._atrium_watched = watched  # keep them alive
    return provider


# --- the shared pieces zen-theme rewrites -----------------------------------

FORK = os.path.dirname(os.path.dirname(os.path.dirname(os.path.realpath(__file__))))
GTK_SRC = os.path.join(FORK, "theme", "gtk", "src")      # Vanta, by hand
GTK_SAME = os.path.join(FORK, "theme", "gtk", "shadcn")  # what is the same in every look
KITTY_SRC = os.path.join(FORK, "theme", "kitty")
if os.access(os.path.join(FORK, "theme"), os.W_OK):      # run from the source tree
    GTK_OUT = GTK_SAME                                   # GTK_THEME=shadcn
    KITTY = KITTY_SRC
else:                                                    # installed: written per user
    USER_DATA = os.path.expanduser("~/.local/share/atrium")
    GTK_OUT = os.path.join(USER_DATA, "share", "themes", "shadcn")
    KITTY = os.path.join(USER_DATA, "kitty")
SEE_THROUGH_FILE = os.path.expanduser("~/.config/zen-desktop/see-through.css")


def read_see_through():
    """Percent see-through of app windows (0 = solid), from see-through.css."""
    try:
        with open(SEE_THROUGH_FILE) as file:
            found = re.search(r"rgba\(\d+, \d+, \d+, ([0-9.]+)\)", file.read())
        return round((1 - float(found.group(1))) * 100) if found else 0
    except (OSError, ValueError):
        return 0


def write_see_through(percent):
    """How see-through app windows are: CSS the shadcn theme imports last.
    Returns whether that changed anything, like the others below."""
    opacity = max(0.4, min(1.0, 1 - percent / 100))
    text = ("/* written by the top bar's Appearance menu: how see-through windows are */\n"
            f":root {{ --window-bg-color: rgb(10 10 10 / {opacity * 100:.0f}%); }}\n"
            f"window.background, .background {{ background-color: rgba(10, 10, 10, {opacity:.2f}); }}\n")
    os.makedirs(os.path.dirname(SEE_THROUGH_FILE), exist_ok=True)
    return _write(SEE_THROUGH_FILE, css(text))


def _read(*path):
    with open(os.path.join(*path)) as file:
        return file.read()


def _write(path, text):
    """Returns whether that is something new."""
    try:
        if _read(path) == text:
            return False
    except OSError:
        os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path + ".tmp", "w") as file:
        file.write(text)
    os.replace(path + ".tmp", path)
    return True


def font(key, family, points):
    """(family, points) of the font you chose for `key`, or else the look's."""
    import gi
    gi.require_version("Pango", "1.0")
    from gi.repository import Pango
    chosen = setting("interface", key, chosen=True)
    if not chosen:
        return family, points
    chosen = Pango.FontDescription.from_string(chosen)
    return chosen.get_family() or family, chosen.get_size() / Pango.SCALE or points


# The accent colour of Settings > Appearance, as pastels: dark text (#1a1816) reads on each.
SKY, SKY_LINE = "#7dd3fc", "#48849f"
ACCENTS = {"blue": SKY, "teal": "#5eead4", "green": "#86efac", "yellow": "#fcd34d",
           "orange": "#fdba74", "red": "#fca5a5", "pink": "#f9a8d4", "purple": "#c4b5fd",
           "slate": "#cbd5e1", "brown": "#d9bc9c"}


def accent():
    """What is on, chosen or today: the colour you chose, or else sky."""
    try:
        return ACCENTS.get(setting("interface", "accent-color", chosen=True), SKY)
    except Exception:  # an older GNOME has no such setting
        return SKY


def accented(text):
    """The theme's CSS with your accent colour in it."""
    colour = accent()
    if colour == SKY:
        return text
    line = "#" + "".join(f"{round(int(colour[i:i + 2], 16) * .54 + ink * .46):02x}"
                         for i, ink in ((1, 0x1a), (3, 0x18), (5, 0x16)))
    return text.replace(SKY, colour).replace(SKY_LINE, line)


def write_gtk_theme(name=None):
    """The GTK theme (shadcn) in the current look, from Vanta's sources."""
    changed = False
    for root, _dirs, files in os.walk(GTK_SRC):
        for file_name in files:
            text = accented(css(_read(root, file_name), name))
            if not is_dark(name):
                text = text.replace("dark */", "light (Atrium Chalk) */", 1)
            if file_name == "vars.css":  # (libadwaita names them only without GTK_THEME)
                for kind, key, family, points in (
                        ("document", "document-font-name", "Geist", 12),
                        ("monospace", "monospace-font-name", "Geist Mono", 11)):
                    family, points = font(key, family, points)
                    text += (f':root {{ --{kind}-font-family: "{family}"; '
                             f'--{kind}-font-size: {points:g}pt; }}\n')
            changed |= _write(os.path.join(GTK_OUT, os.path.relpath(root, GTK_SRC), file_name), text)
    if GTK_OUT != GTK_SAME:  # installed: the rest of the theme goes along, and your see-through setting
        for root, _dirs, files in os.walk(GTK_SAME):
            part = os.path.relpath(root, GTK_SAME)
            for file_name in files:
                if not os.path.exists(os.path.join(GTK_SRC, part, file_name)):
                    changed |= _write(os.path.join(GTK_OUT, part, file_name), _read(root, file_name))
        link = os.path.join(GTK_OUT, "see-through.css")
        if not os.path.lexists(link):
            os.symlink(SEE_THROUGH_FILE, link)
        if not os.path.exists(SEE_THROUGH_FILE):  # solid; every app would complain without the file
            _write(SEE_THROUGH_FILE, "")
    return changed


def write_kitty(name=None):
    """What kitty.conf includes: the look, and the font and text size you set."""
    family, points = font("monospace-font-name", "Geist Mono", 12)
    size = points * setting("interface", "text-scaling-factor")
    text = _read(KITTY_SRC, f"colors-{name or current()}.conf") + f"font_size {size:g}\n"
    if family != "Geist Mono":
        text += f"font_family {family}\nbold_font auto\n"
    if KITTY != KITTY_SRC:
        _write(os.path.join(KITTY, "kitty.conf"), _read(KITTY_SRC, "kitty.conf"))
    return _write(os.path.join(KITTY, "colors.conf"), text)
