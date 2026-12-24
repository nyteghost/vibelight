import QtQuick 2.9
import QtQuick.Controls 2.2

// Large button for the home page with a focus ring that is easy to see from a distance.
Button {
    id: control
    property bool primary: false

    implicitHeight: 48
    leftPadding: 24
    rightPadding: 24
    font.pixelSize: 17
    font.weight: Font.DemiBold
    font.capitalization: Font.MixedCase
    activeFocusOnTab: true
    Keys.onReturnPressed: clicked()
    Keys.onEnterPressed: clicked()

    contentItem: Label {
        text: control.text
        font: control.font
        color: !control.enabled ? "#94A3B8" : "#F8FAFC"
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
    }
    background: Rectangle {
        radius: 10
        color: !control.enabled ? "#1E293B" :
               control.primary ? (control.down ? "#4338CA" : control.hovered ? "#4F46E5" : "#5457E5") :
                                 (control.down ? "#2A3558" : control.hovered ? "#232D4B" : "#1A2340")
        border.width: control.activeFocus ? 3 : 1
        border.color: control.activeFocus ? "#F8FAFC" : control.primary ? "transparent" : "#2A3558"
    }
}
