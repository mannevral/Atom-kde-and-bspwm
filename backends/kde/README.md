# KDE Plasma Wayland renderer

Atom's KDE backend is a native C++ KWin 6 effect. It subclasses
`KWin::Effect`, paints after the normal scene, and never grabs the keyboard,
starts mouse interception, creates input windows, or handles pointer events.

## Rendering

The renderer reads `compositor-state.json` directly with Qt JSON APIs. It
matches the active `Atom:` terminal titles against the lease tokens and gets
window geometry from `EffectWindow`.

The field is built from the same ten-drop cluster generator used by the
Hyprland renderer (`atom/lava.hpp`). It samples a metaball potential at a
six-logical-pixel grid, joins nearby cores with tapered bridges, mixes each
core's configured pigment, and draws a distinct light outer rim around a
darker solid body. The low-resolution texture uses nearest-neighbor filtering:
the intended result is the crisp pixel-stepped silhouette shown in
`media/preview.png`, not a blurred radial-gradient dot.

KWin composites the transparent texture with its own OpenGL texture shader.
The plugin restores the previous blend state after painting. The effect only
requests repaint while Atom clients exist.

## Build and install

Run `atom -kde`. The launcher builds the plugin against the installed KWin
headers and libraries with CMake, then installs it under the user's
`~/.local/lib/qt6/plugins/kwin/effects/plugins` directory. It adds that
directory to `QT_PLUGIN_PATH` through a Plasma environment script and stores
the Atom runtime path in the `Effect-atom-kde` KWin config group.

The first installation may require a full Plasma logout/login so KWin inherits
the plugin search path. Run `atom -kde` again after logging back in.

Required development packages on Arch Linux:

```sh
sudo pacman -S --needed base-devel cmake extra-cmake-modules qt6-base kwin vulkan-headers
```

The previous declarative `SceneEffect` renderer has been removed. No
`QML_XHR_ALLOW_FILE_READ` workaround is required by the native effect.

The plugin API is tied to the installed KWin version. Build it on the target
system against that system's KWin headers; do not copy a prebuilt plugin from
another KWin release. The implementation still needs validation in a live
Plasma Wayland session before it can be considered production-ready.
