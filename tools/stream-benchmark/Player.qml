import QtQuick
import QtQuick.Window
import QtMultimedia
import QtQuick3D

Window {
    id: root
    title: "VibeLight benchmark"
    flags: Qt.Window | Qt.FramelessWindowHint
    color: "transparent"
    Rectangle { anchors.fill: parent; visible: root.phase !== 0; color: "#0b1726" }
    required property url clip
    property int phase: -1
    property real flightSeconds: 0
    signal begin()
    signal stopRun(string reason)
    signal videoFrame(real position)
    onClosing: function(close) { root.stopRun("closed") }
    onPhaseChanged: {
        if (phase === 1) player.play()
        else if (phase === 2 || phase === -2) player.stop()
    }

    Item {
        anchors.fill: parent
        focus: true
        Keys.onPressed: function(event) {
            if (event.isAutoRepeat) return
            if (event.key === Qt.Key_Escape) root.stopRun("cancelled")
            if (event.key === Qt.Key_Space && root.phase === -1) root.begin()
        }

        Column {
            anchors.centerIn: parent
            visible: root.phase === -1
            spacing: 22
            Text { text: "VIBELIGHT    /    60 SECOND CHECK"; font.letterSpacing: 3; color: "#6fe1d9"; font.pixelSize: 16 }
            Text { text: "Ready for the benchmark"; color: "white"; font.pixelSize: 36; font.bold: true }
            Text {
                text: "1. Open VibeLight shortcuts → Tools & session → Arm 3-phase benchmark.\n2. Return here and press Space once. Leave the desktop still.\n3. Keep this window focused. Press Esc to stop."
                color: "#d0dfef"; font.pixelSize: 18; lineHeight: 1.55
            }
            Text { text: "20 s idle desktop    /    20 s local video    /    20 s 3D flight"; color: "#8ba6c3"; font.pixelSize: 16 }
        }

        MediaPlayer {
            id: player
            source: root.clip
            videoOutput: video
            onErrorOccurred: function(error, errorString) {
                console.warn("Local playback failure", errorString)
                root.stopRun("video_error")
            }
        }
        VideoOutput {
            id: video
            anchors.fill: parent
            visible: root.phase === 1
        }
        Connections {
            target: video.videoSink
            function onVideoFrameChanged() { root.videoFrame(player.position) }
        }

        // Amber viaduct over a blue city. Every position derives from the same
        // monotonic path and index, independent of the number of frames drawn.
        Loader {
            anchors.fill: parent
            active: root.phase === 2
            sourceComponent: Component {
                View3D {
                    id: scene
                    readonly property real t: root.flightSeconds
                    environment: SceneEnvironment {
                        backgroundMode: SceneEnvironment.Color
                        clearColor: "#98c6eb"
                    }
                    PerspectiveCamera {
                        id: cameraNode
                        clipNear: 5
                        clipFar: 30000
                        fieldOfView: 66
                        position: Qt.vector3d(155*Math.sin(scene.t*0.74), 310+115*Math.cos(scene.t*0.53), 1200-620*scene.t)
                        eulerRotation: Qt.vector3d(-8+4*Math.sin(scene.t*0.62), 9*Math.cos(scene.t*0.74), 4*Math.sin(scene.t*0.74))
                    }
                    DirectionalLight {
                        eulerRotation: Qt.vector3d(-42,-38,0)
                        color: "#ffe1ae"
                        ambientColor: "#647894"
                        brightness: 1.4
                    }
                    DirectionalLight { eulerRotation: Qt.vector3d(-25,145,0); color: "#8bc7ed"; brightness: 0.7 }
                    PrincipledMaterial { id: slate; baseColor: "#345270"; roughness: 0.6 }
                    PrincipledMaterial { id: amber; baseColor: "#ff922e"; emissiveFactor: Qt.vector3d(0.24,0.07,0.01) }
                    PrincipledMaterial { id: porcelain; baseColor: "#e0e7f1" }
                    PrincipledMaterial { id: ocean; baseColor: "#126c87"; metalness: 0.3 }
                    Model { source: "#Cube"; position: Qt.vector3d(0,-55,-7000); scale: Qt.vector3d(170,1,200); materials: [ocean] }
                    Model { source: "#Cube"; position: Qt.vector3d(0,28,-7000); scale: Qt.vector3d(4,0.45,200); materials: [slate] }
                    Repeater3D {
                        model: 144
                        delegate: Node {
                            id: tower
                            required property int index
                            readonly property int side: index % 2 ? 1 : -1
                            readonly property real h: 180 + (index*173 % 670)
                            x: side * (540 + (index*47 % 150) + (index%4 >= 2 ? 570 : 0))
                            z: 1400 - 450*Math.floor(index/4) - (index%4)*68
                            Model {
                                source: "#Cube"; y: parent.h/2
                                scale: Qt.vector3d(2.8,parent.h/100,3.1)
                                materials: [tower.index % 3 === 0 ? porcelain : slate]
                            }
                            Model {
                                source: "#Cube"; y: parent.h-28
                                scale: Qt.vector3d(3,0.22,3.3)
                                materials: [amber]
                            }
                            Model {
                                source: "#Cube"; y: parent.h*0.55; x: -parent.side*142
                                scale: Qt.vector3d(0.08,parent.h*0.008,1.5)
                                materials: [ocean]
                            }
                        }
                    }
                    Repeater3D {
                        model: 68
                        delegate: Node {
                            required property int index
                            z: 1450 - 250*index
                            Model { source: "#Cube"; y: 52; scale: Qt.vector3d(0.18,0.04,1.5); materials: [porcelain] }
                            Model { source: "#Cube"; x: 200; y: 75; scale: Qt.vector3d(0.1,0.55,2.45); materials: [amber] }
                            Model { source: "#Cube"; x: -200; y: 75; scale: Qt.vector3d(0.1,0.55,2.45); materials: [amber] }
                        }
                    }
                }
            }
        }
    }
}
