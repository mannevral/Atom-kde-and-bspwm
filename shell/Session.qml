pragma Singleton

import QtQuick
import Quickshell
import Quickshell.Io

Singleton {
    id: root

    property var appearance: ({})
    readonly property bool reducedMotion: appearance.reducedMotion === true
    readonly property color background: appearance.palette?.background || system.window
    readonly property color foreground: appearance.palette?.foreground || system.windowText
    readonly property color accent: appearance.palette?.accent || system.highlight
    readonly property color cool: appearance.palette?.cool || mix(system.highlight, system.windowText, 0.25)
    readonly property color secondary: appearance.palette?.secondary || system.midlight

    function mix(a: color, b: color, amount: real): color {
        return Qt.rgba(a.r * (1 - amount) + b.r * amount, a.g * (1 - amount) + b.g * amount, a.b * (1 - amount) + b.b * amount, 1);
    }

    function parseAppearance(text: string): var {
        const value = JSON.parse(text);
        if (!value || typeof value !== "object" || Array.isArray(value))
            throw new Error("Expected an appearance object");
        if (value.reducedMotion !== undefined && typeof value.reducedMotion !== "boolean")
            throw new Error("reducedMotion must be a boolean");
        if (value.palette !== undefined) {
            if (!value.palette || typeof value.palette !== "object" || Array.isArray(value.palette))
                throw new Error("palette must be an object");
            for (const role of ["background", "foreground", "accent", "cool", "secondary"]) {
                const color = value.palette[role];
                if (color !== undefined && (typeof color !== "string" || !/^#[0-9a-fA-F]{6}$/.test(color)))
                    throw new Error("Invalid palette color: " + role);
            }
        }
        return value;
    }

    SystemPalette {
        id: system
        colorGroup: SystemPalette.Active
    }

    FileView {
        id: config

        path: (Quickshell.env("XDG_CONFIG_HOME") || Quickshell.env("HOME") + "/.config") + "/atom/appearance.json"
        watchChanges: true
        printErrors: false
        onFileChanged: reload()
        onLoaded: {
            try {
                root.appearance = root.parseAppearance(text());
            } catch (error) {
                console.warn("Atom: keeping the last valid appearance:", String(error));
            }
        }
        onLoadFailed: error => {
            if (error === FileViewError.FileNotFound)
                root.appearance = ({});
            else
                console.warn("Atom: could not read appearance:", FileViewError.toString(error));
        }
    }
}
