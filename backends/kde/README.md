# KDE Plasma Wayland renderer

The previous KDE renderer used KWin's declarative `SceneEffect`. This was
the wrong API for a passive desktop decoration: KWin implements it on top of
`QuickSceneEffect`, which grabs keyboard focus and intercepts pointer input
when activated. That made Plasma appear frozen while Atom windows were open.

**The legacy renderer is now disabled and removed by the launcher.** The
installer writes `atom-kdeEnabled=false`, unloads the old effect, and refuses
to start the KDE backend rather than risk capturing desktop input.

A replacement must be a native KWin effect that draws after the normal scene
without calling `grabKeyboard()` or `startMouseInterception()`. The old QML
files are retained only as historical reference and are not installed.

Do not re-enable `atom-kde` manually. The KDE backend will be restored after
the passive native renderer has been implemented and tested in a live Plasma
Wayland session.
