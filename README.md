# Atrium

A spatial desktop for Linux: a full VR desktop environment where apps live as
windows around you, built for headsets rather than streamed into one.

**Early alpha.** Made for Ubuntu 26.04 and a Meta Quest on a USB cable; tested
on one PC and one Quest 2.

[![Spatial Computing for Linux: watch the film](https://atrium.institute/media/film.jpg)](https://youtu.be/KtDk3A89IwM)

**[Watch the film](https://youtu.be/KtDk3A89IwM)**, four minutes on YouTube.

## Install

Open a terminal and paste this:

```sh
curl -fsSL https://atrium.institute/install.sh | bash
```

It installs the desktop, puts the app on your Quest, and adds the assistant
(Hermes Agent) and voice typing if you want them. The questions come first; the
long downloads run by themselves after that. When it's done, log out, choose
**Atrium** from the gear menu on the login screen, and log in.

The only things it can't do for you:

- Switch on **Developer Mode** on the Quest. It shows you how, once.
- Make your **keys**. The assistant needs one from DeepSeek; natural spoken
  replies and live calls need one from OpenAI. Both are paid services, and both
  are optional.

If something fails, run `atrium-setup` again: it skips what is done.

**Rather click?** Download `atrium_0.1.2_amd64.deb`, open it, press Install, then
open **Set up Atrium** from your apps.

**Updates:** the package adds an apt source,
`/etc/apt/sources.list.d/atrium.sources`, so new versions come with your normal
Ubuntu updates. To turn that off, change `Enabled: yes` to `no` in that file.
Removing Atrium removes it.

| Later | |
|---|---|
| Is everything all right? | `atrium-check` |
| Add or change keys | `atrium-setup keys` |
| Remove it all | `atrium-headset remove; atrium-ai-setup remove; sudo apt remove atrium` |

Your normal desktop stays as it is: choose it from the same gear menu. Hermes
Agent stays when you remove Atrium, in case you use it elsewhere;
`hermes uninstall` takes it off.

## What's here

| Folder | What it is |
|---|---|
| `zen` | the compositor (from Zwin) |
| `zen-remote` | the link to the headset (from Zwin) |
| `zen-mirror` | the headset app (from Zwin) |
| `zennist`, `zukou`, `zwin` | the room, its 3D library, the protocol (from Zwin) |
| `zen-home` | bar, launcher, assistant panel, lock, voice, settings, AI control API |
| `theme`, `brand` | the looks and the logo |
| `packaging` | everything that turns this into a package |

Build it yourself: `BUILDING.md`. Licences: `LICENSE`, `THIRD-PARTY.md`.

Atrium grew from [Zwin](https://www.zwin.dev/) by Akihiro Kiuchi and Taishi
Eguchi. It isn't affiliated with or endorsed by the Zwin project.
