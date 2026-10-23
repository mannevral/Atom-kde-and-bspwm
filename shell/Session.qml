pragma Singleton
import QtQuick
import Quickshell
import Quickshell.Io
Singleton {
    id: root
    SystemPalette { id: system; colorGroup: SystemPalette.Active }
    property var appearance: ({})
    readonly property bool loaded: true
    readonly property bool reducedMotion: appearance.reducedMotion === true
    function mix(a: color, b: color, amount: real): color {
        return Qt.rgba(a.r*(1-amount)+b.r*amount,a.g*(1-amount)+b.g*amount,a.b*(1-amount)+b.b*amount,1);
    }
    readonly property color background: appearance.palette?.background || system.window
    readonly property color foreground: appearance.palette?.foreground || system.windowText
    readonly property color accent: appearance.palette?.accent || system.highlight
    readonly property color cool: appearance.palette?.cool || mix(system.highlight,system.windowText,.25)
    readonly property color secondary: appearance.palette?.secondary || system.midlight
    FileView {
        id: config
        path: (Quickshell.env("XDG_CONFIG_HOME") || Quickshell.env("HOME")+"/.config")+"/atom/appearance.json"
        watchChanges: true
        printErrors: false
        onFileChanged: reload()
        onLoaded: {
            try {
                const value=JSON.parse(text());
                if(!value || typeof value !== "object" || Array.isArray(value))throw new Error("Expected an object");
                if(value.reducedMotion !== undefined && typeof value.reducedMotion !== "boolean")throw new Error("Invalid reducedMotion");
                if(value.palette !== undefined) {
                    if(!value.palette || typeof value.palette !== "object" || Array.isArray(value.palette))throw new Error("Invalid palette");
                    for(const role of ["background","foreground","accent","cool","secondary"])
                        if(value.palette[role] !== undefined && !/^#[0-9a-fA-F]{6}$/.test(value.palette[role]))throw new Error("Invalid color: "+role);
                }
                root.appearance=value;
            } catch(error) { console.warn("Atom: keeping the last valid appearance:",String(error)); }
        }
        onLoadFailed: root.appearance=({})
    }
}
