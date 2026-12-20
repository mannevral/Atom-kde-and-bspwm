# KDE Plasma Wayland renderer

Atom is installed as a KWin declarative scene effect. KWin supplies the window
model and thumbnails; the effect draws the Atom field in the compositor scene.
This avoids a foreign always-on-top Wayland window.

The package is installed and enabled by `atom -kde`. To install manually:

```sh
kpackagetool6 --type KWin/Effect --install backends/kde
kwriteconfig6 --file kwinrc --group Plugins --key atom-kdeEnabled true
qdbus6 org.kde.KWin /KWin reconfigure
```

The effect is implemented with the public KWin QML effect API.
