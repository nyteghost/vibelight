import QtQuick 2.0
import QtQuick.Controls 2.5
import QtQuick.Controls.Material 2.2 as M
import QtQuick.Window 2.2

Dialog {
    // Used by the PyroWave calibration dialog to scale its layout.
    property var hostWindow: parent ? parent.Window.window : null
    // Material Dark dims with a light scrim, which turns the near-black window grey.
    // Light and other styles keep their own default; main.cpp fixes the theme at startup.
    property Component darkScrim: Rectangle {
        color: "#B3000000"
        Behavior on opacity { NumberAnimation { duration: 150 } }
    }
    // Separates the dialog from the dark backdrop without lowering button contrast.
    // On top, because the title and footer paint over the background's own border.
    property Component outline: Rectangle {
        anchors.fill: parent
        z: 1
        radius: background.radius
        color: "transparent"
        border.color: "#3B4A78"
    }
    modal: true
    anchors.centerIn: Overlay.overlay

    Component.onCompleted: {
        if (M.Material.theme === M.Material.Dark) {
            Overlay.modal = darkScrim
            outline.createObject(background.parent)
        }
    }

    onClosed: {
        // We must force focus back to the last item. If we don't,
        // gamepad and keyboard navigation will break after a
        // dialog appears.
        stackView.forceActiveFocus()
    }
}
