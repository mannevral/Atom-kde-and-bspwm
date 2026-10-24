pragma Singleton
import QtQuick
import Quickshell
import ".." as Shell

Singleton {
    readonly property color accent: Shell.Session.accent
    readonly property color cool: Shell.Session.cool
    readonly property color secondary: Shell.Session.secondary
}
