# 0.1.3 (alpha)

Two things people asked for:

- **Save your window arrangement.** In the Control Center under Display, "Save this one" remembers where every window is. "Put it back" brings them back to those places, and opens the apps you closed.
- **Your own accent colour.** Atrium now uses the colour you pick in Ubuntu's Settings, under Appearance, in a soft shade.

**To update:** install Ubuntu's updates, log in to Atrium again, and plug in the headset so it gets the matching app.

# 0.1.2 (alpha)

**A security fix. Please update.**

- Atrium now only connects to a headset through the USB cable. Before, it also listened for headsets on your network, so another device on the same network could have posed as one, seen your windows and clicked in them. We don't know of anyone who did. The headset app now only takes connections through the cable, too.
- The README now says how updates reach you, and how to turn them off.

**To update:** install Ubuntu's updates, log in to Atrium again, and plug in the headset so it gets the matching app.

# 0.1.1 (alpha)

- Updates come with Ubuntu's: new versions of Atrium now show up in Ubuntu's Software Updater, together with everything else.
- After an update, Atrium puts the matching app on your headset the next time you plug it in.
- Atrium tells you when a new version is ready, and when it has been updated. It never restarts while you use it: the new version starts at your next login.

**Coming from 0.1.0?** Run the install command one more time, with the headset plugged in:
`curl -fsSL https://atrium.institute/install.sh | bash`

# 0.1.0 (alpha), first public release

A spatial desktop for Linux in a Meta Quest, over USB.

- Linux apps as windows around you, including X11 apps. Move them, resize them, pin them, snap them to halves and quarters, fill the wall, keep one on top.
- Workspaces, an overview of all windows, Alt+Tab, a tidy grid, and theatre: one window as a big curved screen in a dimmed room.
- A bar with your apps, clock, notifications and a Control Center; a launcher that searches apps, files and settings; notes; an emoji picker; night light.
- Quest Touch controllers, hand tracking, your keyboard and mouse, and an on-screen keyboard. The desktop's sound plays in the headset.
- Ubuntu's own questions in front of you: Wi-Fi and administrator passwords, drives, shutting down, an app that wants to see your screen.
- Screenshots, recording, and sharing a window or the desktop in a video call.
- High contrast, large text, a magnifying lens, a screen reader, and clicking by holding still.
- A lock screen with idle lock and your Linux password.
- Two looks, Chalk (light) and Vanta (dark). It starts in the one that matches Ubuntu's light or dark setting.
- A control API for AI agents (command line, MCP and local HTTP).
- Optional: voice typing on your PC, and an assistant that can work the desktop, with your own keys.

## Known issues

- Tested on one PC (Ubuntu 26.04, NVIDIA GTX 970) and one Quest 2 only. Much of it has mostly been through automatic checks with a simulated headset.
- USB cable only. If the link drops, Atrium connects again by itself, usually within seconds; if it doesn't, plug the cable in again or run `atrium-headset open`.
- You sign in on the PC's monitor first: Ubuntu's login screen isn't in the headset.
- While Atrium runs with the headset plugged in, the headset's screen stays on, even when you take it off.
- The lock screen takes your password only, not a fingerprint or a smart card.
- You can't drag things from one older X11 app into another.
- Night light warms the windows and the bar, but not the room.
- Ubuntu's accent colours have no effect, and GNOME extensions don't run in Atrium.
- Voice typing understands English only.
