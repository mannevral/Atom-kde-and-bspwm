pragma Singleton
import QtQuick
import Quickshell

Singleton {
    readonly property bool reduced: Session.reducedMotion
}
