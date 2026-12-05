import QtQuick 2.0
import QtQuick.Controls 2.5
import QtQuick.Window 2.2

Dialog {
    // Used by the PyroWave calibration dialog to scale its layout.
    property var hostWindow: parent ? parent.Window.window : null
    modal: true
    anchors.centerIn: Overlay.overlay

    onClosed: {
        // We must force focus back to the last item. If we don't,
        // gamepad and keyboard navigation will break after a
        // dialog appears.
        stackView.forceActiveFocus()
    }
}
