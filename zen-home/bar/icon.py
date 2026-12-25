"""One picture on the dock: an app, a drive, the wastebasket."""
from gi.repository import Gtk

CSS = """
.app-dots { margin-top: 1px; min-height: 4px; }
.app-button.minimized image { opacity: 0.45; }
.app-badge { background-color: #fafafa; color: #0a0a0a; border-radius: 9999px;
  font-size: 12px; font-weight: 700; min-width: 16px; min-height: 0; padding: 0 2px; margin: -5px -8px 0 0; }
.app-number { background-color: #262626; color: #fafafa; border: 1px solid #525252; border-radius: 8px;
  font-size: 14px; font-weight: 700; min-width: 18px; min-height: 0; padding: 0 2px; }
.app-progress trough, .app-progress progress { min-height: 3px; border-radius: 9999px; }
.app-progress trough { background-color: #262626; min-width: 24px; }
.app-progress progress { background-color: var(--sky); }
@keyframes wanted { 25% { transform: rotate(-12deg); } 75% { transform: rotate(12deg); } }
.app-button.wanted image { animation: wanted 350ms ease-in-out 5; }
.app-button.wanted .app-dot { background-color: #fb923c; min-width: 10px; }
.app-button.dragged { opacity: 0.35; }
.app-button.before { box-shadow: -3px 0 0 0 #fafafa; }
.app-button.after { box-shadow: 3px 0 0 0 #fafafa; }
.app-button.into { background-color: var(--fill-press); border-color: #fafafa; border-style: dotted; }
"""


class Icon(Gtk.Button):
    """A picture, on it a count, below it dots for the windows or progress."""

    def __init__(self, press, menu):
        super().__init__()
        self.add_css_class("bar-button")
        self.add_css_class("app-button")
        self.image, self.name = Gtk.Image(), ""
        self.count = Gtk.Label(halign=Gtk.Align.END, valign=Gtk.Align.START)
        self.count.add_css_class("app-badge")
        over = Gtk.Overlay(child=self.image, halign=Gtk.Align.CENTER)
        over.add_overlay(self.count)
        self.number = Gtk.Label(halign=Gtk.Align.CENTER, valign=Gtk.Align.CENTER, visible=False)
        self.number.add_css_class("app-number")
        over.add_overlay(self.number)
        self.progress = Gtk.ProgressBar()
        self.progress.add_css_class("app-progress")
        self.dots = Gtk.Box(spacing=2, halign=Gtk.Align.CENTER)
        self.dots.add_css_class("app-dots")
        column = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        for part in (over, self.progress, self.dots):
            column.append(part)
        self.set_child(column)
        self.connect("clicked", lambda *_: press())
        self.on_button(3, menu)

    def on_button(self, number, run):
        click = Gtk.GestureClick(button=number)
        click.connect("pressed", lambda *_: run())
        self.add_controller(click)

    def css(self, name, on):
        (self.add_css_class if on else self.remove_css_class)(name)

    def numbered(self, text):
        """Its number for Super+1 ... 0, or None."""
        self.number.set_label(text or "")
        self.number.set_visible(bool(text))

    def fill(self, name, icon, size, windows=(), count=0, progress=None, wanted=False):
        self.name = name
        self.set_tooltip_text(name)
        if icon:
            self.image.set_from_gicon(icon)
        else:
            self.image.set_from_icon_name("application-x-executable-symbolic")
        self.image.set_pixel_size(size)
        self.count.set_label(str(min(count, 99)))
        self.count.set_visible(count > 0)
        self.progress.set_visible(progress is not None)
        self.progress.set_fraction(progress or 0)
        self.dots.set_visible(progress is None)
        while dot := self.dots.get_first_child():
            self.dots.remove(dot)
        for window in windows[:4] or [None]:
            dot = Gtk.Box()
            dot.add_css_class("app-dot")
            if window is not None:
                dot.add_css_class("focused" if window.get("focused") else "running")
            self.dots.append(dot)
        self.css("minimized", windows and all(w.get("minimized") for w in windows))
        self.css("wanted", wanted)
