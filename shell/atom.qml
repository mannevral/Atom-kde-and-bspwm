pragma ComponentBehavior: Bound
import QtQuick
import Quickshell
import Quickshell.Io
import "theme" as Palette

// Palette service only. The compositor owns the entire animated field.
ShellRoot {
    id: root
    readonly property string runtime: Quickshell.env("ATOM_RUNTIME")
    readonly property real epochMs: Date.now()
    readonly property bool reduced: Motion.reduced
    readonly property color accent: Palette.Theme.accent
    readonly property color cool: Palette.Theme.cool
    readonly property color secondary: Palette.Theme.secondary
    readonly property color background: Session.background
    readonly property color foreground: Session.foreground
    function publish(): void {
        if (!Session.loaded) return;
        visualFile.setText(JSON.stringify({epochMs: root.epochMs, reduced: root.reduced,
            palette: {background: String(root.background), accent: String(root.accent),
                      cool: String(root.cool), secondary: String(root.secondary), foreground: String(root.foreground)}}));
    }
    FileView { id: visualFile; path: root.runtime + "/visual.json"; printErrors: false }
    onAccentChanged: publish()
    onCoolChanged: publish()
    onSecondaryChanged: publish()
    onBackgroundChanged: publish()
    onForegroundChanged: publish()
    onReducedChanged: publish()
    Connections { target: Session; function onLoadedChanged(): void { root.publish(); } }
    Component.onCompleted: publish()
    Process {
        command: [Quickshell.env("ATOM_PYTHON"), Quickshell.env("ATOM_COMMAND"), "--watch"]
        running: true
        onExited: Qt.quit()
    }
}
