import QtQuick 2.0
import QtQuick.Controls 2.2
import QtQuick.Window 2.2

Menu {
    property var initiator

    onClosed: {
        // Qt 6.2 can leave key focus on the window root after dismissing a menu.
        // Respect focus already transferred to a dialog or another control.
        if (initiator && initiator.focus && initiator.visible && initiator.enabled) {
            var win = initiator.Window.window
            if (win && win.activeFocusItem === win.contentItem)
                initiator.forceActiveFocus(Qt.PopupFocusReason)
        }
    }

    onOpened: {
        // If the initiating object currently has keyboard focus,
        // give focus to the first visible and enabled menu item
        if (initiator.focus) {
            for (var i = 0; i < count; i++) {
                var item = itemAt(i)
                if (item.visible && item.enabled) {
                    item.forceActiveFocus(Qt.TabFocusReason)
                    break
                }
            }
        }
    }
}
