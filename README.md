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

The renderer follows the current window positions inside Hyprland. Default colors
follow the Qt system palette. A live appearance file can override semantic colors
and enable reduced motion.

## Install

Requires **Hyprland 0.56.2** with matching development headers and an OpenGL
renderer, Quickshell **0.3.2**, Python **3.10+**, a C++26-capable compiler,
`pkg-config`, and json-c. Atom builds a native Hyprland plugin; its headers must
match the running compositor.

On Arch Linux, install the dependencies first:

```sh
sudo pacman -S --needed git hyprland quickshell python gcc pkgconf json-c
```

Clone and install the command for your user — the installer itself needs no `sudo`:

```sh
git clone https://github.com/IhTiYaR0/Atom.git
cd Atom
./install.sh
export PATH="$HOME/.local/bin:$PATH"
atom
```

Keep the checkout in place: `atom` links to its launcher. If your shell does not
already include `~/.local/bin`, add the PATH line to `~/.bashrc` or `~/.zshrc`.
The installer preserves existing commands; use `./install.sh --prefix DIRECTORY`
to choose another location.

The native renderer builds on first launch and is cached automatically.
To compile ahead of time without loading it: `./bin/atom --build`. After upgrading Hyprland, restart
its session so the running compositor and installed headers match.

## Use

Start with `atom`. To give neighboring cores different colors, use separate windows:

```sh
atom -c red
```

```sh
atom -c blue
```

Float the windows and bring them together using your Hyprland move bindings.
Tiled neighbors may already connect.

| Color | Example |
| --- | --- |
| Live theme | `atom` |
| Name | `atom -c purple` |
| HEX | `atom -c '#d98c78'` |
| Theme role | `atom -c cool` |

English and Russian color names are supported. Press **C** to cycle theme roles.
Exit with **Q**, **Esc**, or **Ctrl+C**. Restart Atom after updating.

Up to **16 cores** can interact. Separate local windows with OSC 2 title support
are required; tested with Foot.
Tabs, tmux, SSH, and other compositors are currently unsupported.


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

Run it inside a local Hyprland terminal. Install headers matching the running
compositor; other Hyprland releases may need API changes. Logs are in
`$XDG_RUNTIME_DIR/atom/$HYPRLAND_INSTANCE_SIGNATURE/overlay.log`.
After updating Atom, exit old instances with **Q** and restart. If a forced stop
leaves terminal input in an unusual state, run `reset`.

</details>

---

Inspired by [lavat](https://github.com/AngelJumbo/lavat). Built with Python, C++,
and Quickshell. [MIT](LICENSE).

For the source layout and local checks, see [CONTRIBUTING.md](CONTRIBUTING.md).
