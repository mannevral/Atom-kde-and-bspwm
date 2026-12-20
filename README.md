<p align="center">
  <img src="media/banner.svg" width="100%" alt="Atom — Lava between terminals">
</p>

<p align="center">
  <b>A little living lava in every terminal.</b><br>
  Bring windows together. Watch their cores connect, blend, and flow.
</p>

<p align="center">
  <a href="#demo">Demo</a> · <a href="#install">Install</a> · <a href="#use">Use</a> · <a href="README.ru.md">Русский</a>
</p>

<p align="center">
  <img src="https://img.shields.io/badge/Linux-Hyprland-555555?style=flat-square" alt="Linux / Hyprland">
  <img src="https://img.shields.io/badge/status-preview-777777?style=flat-square" alt="Development preview">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-555555?style=flat-square" alt="MIT license"></a>
</p>

## Demo

<p align="center">
  <a href="media/demo.mp4">
    <picture>
      <source media="(prefers-reduced-motion: reduce)" srcset="media/preview.png">
      <img src="media/demo.gif" width="100%" alt="Real desktop recording: open three terminals, run atom, drag the windows together and separate them">
    </picture>
  </a>
</p>

<p align="center">
  <a href="media/demo.mp4"><b>Watch the full-quality video · 1080p / 60 fps</b></a><br>
  <sub>Recorded on a real Hyprland desktop. Open a terminal. Run atom. Bring windows together.</sub>
</p>

## How it works

| 01 · Open | 02 · Run | 03 · Connect |
| :--- | :--- | :--- |
| Open a few ordinary terminal windows. | Type `atom`. One living core appears in each window. | Move them closer: the lava joins, colors blend, and little waves pass through. |

Move apart to stretch and break the bridge. Three or more cores can interact;
each core stays centered in its own window.

Atom has three independent renderers:

- **Hyprland** — the original native OpenGL compositor plugin.
- **KDE Plasma Wayland** — a native C++ KWin 6 effect. It paints the metaball field over the scene without intercepting input; live Plasma validation is still required.
- **bspwm/X11** — a standalone X11/Cairo overlay that tracks Atom window titles and geometry.

Run `atom` for automatic backend detection, or force one with `-hyprland`,
`-kde`, or `-bspwm`.

## Install

Base requirements are Python 3.10+ and Quickshell 0.3.2. Additional
packages depend on the selected backend.

On Arch Linux:

```sh
sudo pacman -S --needed git python quickshell
```

For bspwm/X11, also install Cairo, X11, XRender, Xext, json-c, pkg-config,
and a C++ compiler:

```sh
sudo pacman -S --needed gcc pkgconf cairo libx11 libxrender libxext json-c
```

For KDE, also install CMake, Extra CMake Modules, Qt 6, and headers for the installed KWin version:

```sh
sudo pacman -S --needed base-devel cmake extra-cmake-modules qt6-base kwin vulkan-headers
```

For Hyprland, install Hyprland and its matching development headers:

```sh
sudo pacman -S --needed hyprland gcc pkgconf json-c
```

Clone and install the command for your user — the installer itself needs no `sudo`:

```sh
git clone https://github.com/mannevral/Atom-kde-and-bspwm.git
cd Atom-kde-and-bspwm
./install.sh
export PATH="$HOME/.local/bin:$PATH"
atom
```

Keep the checkout in place: `atom` links to its launcher. If your shell does not
already include `~/.local/bin`, add the PATH line to `~/.bashrc` or `~/.zshrc`.
The installer preserves existing commands; use `./install.sh --prefix DIRECTORY`
to choose another location.

The bspwm renderer is compiled on first launch and cached. The Hyprland plugin
is also built automatically; to prebuild it, run `./bin/atom -hyprland --build`.
`atom -kde` builds the native C++ plugin against the installed KWin version
and installs it into the per-user Qt plugin directory. The first install may
require a Plasma logout/login so KWin can discover the new plugin path.

## Use

Start with `atom` for automatic backend detection, or force a backend:

```sh
atom -bspwm
atom -hyprland
```

The KDE backend is an experimental native KWin effect. It tracks terminal
window stacking, magnetically connects nearby frame edges, and blends colors
across connected cores. Performance and visual behavior should be validated
on the target Plasma setup.

To give neighboring cores different colors, use separate windows:

```sh
atom -c red
```

```sh
atom -c blue
```

Bring windows together using your window manager. bspwm transparency requires
a running X11 compositor such as picom.

| Color | Example |
| --- | --- |
| Live theme | `atom` |
| Name | `atom -c purple` |
| HEX | `atom -c '#d98c78'` |
| Theme role | `atom -c cool` |

English and Russian color names are supported. Press **C** to cycle theme roles.
Exit with **Q**, **Esc**, or **Ctrl+C**. Restart Atom after updating.

Up to **16 cores** can interact. Separate local windows with OSC 2 title support
are required; tested with Foot. Tabs, tmux, and SSH are unsupported. The KDE
effect and bspwm overlay use their own field renderers and do not yet reproduce
the Hyprland shader pixel-for-pixel.


<details>
<summary>Appearance and reduced motion</summary>

Atom uses your Qt system palette by default. Optional overrides live in
`~/.config/atom/appearance.json` (or `$XDG_CONFIG_HOME/atom/appearance.json`):

```json
{
  "reducedMotion": true
}
```

An optional `palette` object accepts `background`, `foreground`, `accent`, `cool`,
and `secondary` as `#RRGGBB` colors. Changes apply live; removing the file restores the system palette. Invalid updates keep the
last valid appearance. Explicit `-c` colors remain independent of theme roles.

</details>

<details>
<summary>If Atom does not start</summary>

Run it inside a local terminal. KDE requires Plasma Wayland with KWin 6;
bspwm requires an X11 session, bspwm, and a compositor such as picom. Hyprland
requires development headers matching the running compositor. Logs are in
`$XDG_RUNTIME_DIR/atom/none/overlay.log` for KDE/bspwm, or the current
Hyprland session directory.
After updating Atom, exit old instances with **Q** and restart. If a forced stop
leaves terminal input in an unusual state, run `reset`.

</details>

---

Inspired by [lavat](https://github.com/AngelJumbo/lavat). Built with Python, C++,
and Quickshell. [MIT](LICENSE).

For the source layout and local checks, see [CONTRIBUTING.md](CONTRIBUTING.md).
