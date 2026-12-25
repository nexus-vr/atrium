"""The Control Center's Alerts tab: what is playing, Do Not Disturb, and the
notifications, newest first, each app's together."""
import time

from gi.repository import Gio, GLib, Gtk

import apps
import media
import rows
from toast import follow_link, set_picture

CSS = """
.note { padding: 8px 10px; border-radius: 12px; }
.note:hover { background-color: var(--fill); }
.note-title { color: #fafafa; font-size: 14px; font-weight: 600; }
.note-body { color: #d4d4d4; font-size: 14px; }
.note-body link { color: #fafafa; text-decoration: underline; }
"""


def ago(ts):
    """'now', '5 min ago', '2 h ago'."""
    seconds = max(0, time.time() - ts)
    if seconds < 60:
        return "now"
    if seconds < 3600:
        return f"{int(seconds // 60)} min ago"
    return f"{int(seconds // 3600)} h ago"


class NoteRow(Gtk.Box):
    def __init__(self, server, nid, close_menu):
        super().__init__(orientation=Gtk.Orientation.VERTICAL, spacing=2)
        self.add_css_class("note")
        self.server, self.nid, self.close_menu, self.shown = server, nid, close_menu, None
        top = Gtk.Box(spacing=8)
        self.icon = Gtk.Image(pixel_size=20)
        self.app = Gtk.Label(xalign=0, hexpand=True, ellipsize=3)
        self.app.add_css_class("qs-app")
        self.when = Gtk.Label()
        self.when.add_css_class("qs-when")
        close = Gtk.Button(icon_name="window-close-symbolic", tooltip_text="Dismiss")
        close.add_css_class("row-end")
        close.connect("clicked", lambda *_: server.dismiss(nid))
        for widget in (self.icon, self.app, self.when, close):
            top.append(widget)
        self.append(top)
        self.title = Gtk.Label(xalign=0, wrap=True, wrap_mode=2, lines=2, ellipsize=3,
                               max_width_chars=36)
        self.title.add_css_class("note-title")
        self.body = Gtk.Label(xalign=0, wrap=True, wrap_mode=2, lines=4, ellipsize=3,
                              max_width_chars=36)
        self.body.add_css_class("note-body")
        self.body.connect("activate-link", follow_link)
        self.append(self.title)
        self.append(self.body)
        self.buttons = Gtk.Box(spacing=6, margin_top=4)
        self.append(self.buttons)
        for label in (self.title, self.body):
            click = Gtk.GestureClick()
            click.connect("released", lambda *_: self.body.get_current_uri() or self._press("default"))
            label.add_controller(click)

    def _press(self, key):
        self.close_menu()
        self.server.act(self.nid, key)

    def fill(self, note):
        self.when.set_label(ago(note["ts"]))
        if self.shown == note["ts"]:
            return
        self.shown = note["ts"]
        set_picture(self.icon, note["icon"],
                    apps.info(note["desktop"] + ".desktop") if note["desktop"] else None)
        self.app.set_label(note["app"] or "Notification")
        self.title.set_label(note["summary"])
        self.title.set_visible(bool(note["summary"]))
        self.body.set_markup(note["markup"])
        self.body.set_visible(bool(note["markup"]))
        while (old := self.buttons.get_first_child()) is not None:
            self.buttons.remove(old)
        for key, text in [a for a in note["actions"] if a[0] != "default" and a[1]][:3]:
            button = Gtk.Button(label=text)
            button.add_css_class("qs-small")
            button.connect("clicked", lambda _b, k=key: self._press(k))
            self.buttons.append(button)
        self.buttons.set_visible(self.buttons.get_first_child() is not None)


def page(bar, server):
    popover = bar._page("alerts", "Alerts")
    clear = Gtk.Button(label="Clear")
    clear.add_css_class("qs-small")
    clear.connect("clicked", lambda *_: server.clear())
    box = bar._menu_box(popover, "Notifications", clear)
    try:
        box.append(media.Media())
    except GLib.Error:
        pass
    row = Gtk.Box(spacing=8)
    row.add_css_class("qs-row")
    label = Gtk.Label(label="Do Not Disturb", xalign=0, hexpand=True)
    label.add_css_class("qs-text")
    row.append(label)
    quiet = Gtk.Switch(valign=Gtk.Align.CENTER)
    server.settings.bind("show-banners", quiet, "active", Gio.SettingsBindFlags.INVERT_BOOLEAN)
    row.append(quiet)
    box.append(row)
    opened = set()    # apps whose notifications are all shown

    def make(key):
        if isinstance(key, int):
            return NoteRow(server, key, bar.control.popdown)
        return rows.Row(lambda: (opened.symmetric_difference_update({key[1]}), fill()))
    found = rows.Rows(make)
    scroller = Gtk.ScrolledWindow(propagate_natural_height=True, max_content_height=420)
    scroller.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
    scroller.set_child(found)
    box.append(scroller)

    def fill(*_):
        groups, out = {}, []
        for note in reversed(server.log):
            groups.setdefault(note["app"], []).append(note)
        for app, notes in groups.items():
            whole = app in opened or len(notes) == 1
            out += [(note["id"], {"note": note}) for note in (notes if whole else notes[:1])]
            if len(notes) > 1:
                out.append((("more", app), {"name": "Show less" if whole
                                            else f"{len(notes) - 1} more"}))
        found.fill(out, f"{server.other} shows the notifications" if server.other
                   else "No notifications")
        clear.set_sensitive(bool(server.log))
    server.connect("changed", lambda *_: box.get_mapped() and (fill(), server.unread and server.seen()))
    popover.connect("show", lambda *_: (opened.clear(), server.seen(), fill()))
