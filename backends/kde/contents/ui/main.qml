import QtQuick
import org.kde.kwin

SceneEffect {
    id: effect
    visible: false

    property string runtimePath: "__ATOM_RUNTIME__"
    property var atomWindows: []
    property var atomColors: ({})
    property var palette: ({
        background: "#15151b",
        accent: "#d98c78",
        cool: "#8da9d6",
        foreground: "#eeeeee",
        secondary: "#b5a0d4"
    })

    function readState() {
        if (!runtimePath.length)
            return;
        const request = new XMLHttpRequest();
        request.open("GET", "file://" + runtimePath + "/compositor-state.json");
        request.onreadystatechange = function() {
            if (request.readyState !== XMLHttpRequest.DONE || request.status !== 0 && request.status !== 200)
                return;
            try {
                const state = JSON.parse(request.responseText);
                effect.atomWindows = state.tokens || [];
                effect.atomColors = state.nodeColors || ({});
                effect.palette = state.palette || effect.palette;
                effect.visible = effect.atomWindows.length > 0;
            } catch (error) {
                effect.atomWindows = [];
                effect.visible = false;
            }
        };
        request.send();
    }

    Timer {
        interval: 100
        repeat: true
        running: true
        triggeredOnStart: true
        onTriggered: effect.readState()
    }

    delegate: Item {
        id: scene
        width: SceneView.screen.geometry.width
        height: SceneView.screen.geometry.height

        DesktopBackground {
            output: SceneView.screen
            anchors.fill: parent
        }

        WindowModel { id: windows }

        property var windowRefs: []

        Repeater {
            model: windows
            delegate: Item {
                property var targetWindow: model.window
                x: targetWindow.frameGeometry.x - SceneView.screen.geometry.x
                y: targetWindow.frameGeometry.y - SceneView.screen.geometry.y
                width: targetWindow.frameGeometry.width
                height: targetWindow.frameGeometry.height
                visible: !targetWindow.minimized && !targetWindow.deleted &&
                         targetWindow.output === SceneView.screen &&
                         (targetWindow.onAllDesktops || targetWindow.desktops.length === 0 ||
                          targetWindow.desktops.indexOf(Workspace.currentDesktop) >= 0)

                WindowThumbnail {
                    anchors.fill: parent
                    client: targetWindow
                }

                Component.onCompleted: scene.windowRefs = scene.windowRefs.concat([targetWindow])
                Component.onDestruction: scene.windowRefs = scene.windowRefs.filter(w => w !== targetWindow)
            }
        }

        Canvas {
            id: field
            anchors.fill: parent
            renderTarget: Canvas.FramebufferObject
            renderStrategy: Canvas.Cooperative
            property real phase: 0

            function colorFor(title) {
                const value = effect.atomColors[title] || "theme";
                if (value === "accent") return effect.palette.accent;
                if (value === "cool") return effect.palette.cool;
                if (value === "secondary") return effect.palette.secondary;
                if (value === "theme") return effect.palette.accent;
                return value;
            }

            onPaint: {
                const ctx = getContext("2d");
                ctx.clearRect(0, 0, width, height);
                const nodes = [];
                for (let i = 0; i < scene.windowRefs.length; ++i) {
                    const w = scene.windowRefs[i];
                    if (!w || w.minimized || w.deleted || w.output !== SceneView.screen ||
                        !(w.onAllDesktops || w.desktops.length === 0 ||
                          w.desktops.indexOf(Workspace.currentDesktop) >= 0) ||
                        !w.captionNormal.startsWith("Atom:"))
                        continue;
                    const rect = w.frameGeometry;
                    if (rect.x + rect.width < SceneView.screen.geometry.x ||
                        rect.y + rect.height < SceneView.screen.geometry.y ||
                        rect.x > SceneView.screen.geometry.x + width ||
                        rect.y > SceneView.screen.geometry.y + height)
                        continue;
                    const radius = Math.min(230, Math.min(rect.width, rect.height) * 0.30);
                    nodes.push({
                        x: rect.x + rect.width / 2 - SceneView.screen.geometry.x,
                        y: rect.y + rect.height / 2 - SceneView.screen.geometry.y,
                        r: radius,
                        title: w.captionNormal
                    });
                }

                for (let i = 0; i < nodes.length; ++i) {
                    for (let j = i + 1; j < nodes.length; ++j) {
                        const a = nodes[i], b = nodes[j];
                        const dx = b.x - a.x, dy = b.y - a.y;
                        const distance = Math.sqrt(dx * dx + dy * dy);
                        if (distance > a.r + b.r + 150)
                            continue;
                        const ca = colorFor(a.title), cb = colorFor(b.title);
                        ctx.save();
                        ctx.globalAlpha = Math.max(0, 1 - distance / (a.r + b.r + 150)) * 0.9;
                        const bridgeGradient = ctx.createLinearGradient(a.x, a.y, b.x, b.y);
                        bridgeGradient.addColorStop(0, ca);
                        bridgeGradient.addColorStop(1, cb);
                        ctx.strokeStyle = bridgeGradient;
                        ctx.lineWidth = Math.max(12, Math.min(a.r, b.r) * 0.48);
                        ctx.lineCap = "round";
                        ctx.beginPath();
                        ctx.moveTo(a.x, a.y);
                        ctx.quadraticCurveTo((a.x + b.x) / 2 + Math.sin(phase + i) * 18,
                                             (a.y + b.y) / 2 + Math.cos(phase + j) * 18,
                                             b.x, b.y);
                        ctx.stroke();
                        ctx.restore();
                    }
                }

                for (let i = 0; i < nodes.length; ++i) {
                    const n = nodes[i];
                    const gradient = ctx.createRadialGradient(n.x, n.y, n.r * 0.04,
                                                               n.x, n.y, n.r);
                    gradient.addColorStop(0, colorFor(n.title));
                    gradient.addColorStop(0.58, colorFor(n.title));
                    gradient.addColorStop(1, "transparent");
                    ctx.fillStyle = gradient;
                    ctx.beginPath();
                    ctx.arc(n.x, n.y, n.r, 0, Math.PI * 2);
                    ctx.fill();
                }
                phase += 0.035;
            }

            Timer {
                interval: 16
                repeat: true
                running: effect.visible
                onTriggered: field.requestPaint()
            }
        }
    }
}
