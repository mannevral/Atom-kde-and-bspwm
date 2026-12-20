# KDE Plasma Wayland renderer

Atom is installed as a KWin declarative scene effect. KWin supplies the window
model, window thumbnails, output geometry, and desktop state. The effect redraws
the desktop scene and renders the Atom field in the compositor scene; it does
not create a foreign always-on-top Wayland window.

Run `atom -kde` from a local terminal. The launcher installs the effect into
`~/.local/share/kwin/effects/atom-kde`, substitutes the current runtime-state
path into its QML, enables it in `kwinrc`, and asks KWin to reload its
configuration.

The effect uses the public KWin QML API (`SceneEffect`, `WindowModel`,
`WindowThumbnail`, and `DesktopBackground`). It is a separate Qt Quick
renderer and does not share the Hyprland OpenGL shader.
