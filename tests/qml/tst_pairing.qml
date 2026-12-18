import QtQuick 2.9
import QtQuick.Controls 2.2
import QtQuick.Window 2.2
import QtTest 1.2
import "../../app/gui"

// Pairing PIN dialog in PcView.qml: Vibebeam's web UI is the first place named to
// enter the PIN, Sunshine and Apollo follow as alternatives. The ComputerModel is the
// test stub; nothing here pairs, stores or touches the network.
Item {
    id: window
    width: 900
    height: 650
    StackView { id: stackView; anchors.fill: parent }
    Component { id: pcPage; PcView {} }

    TestCase {
        name: "PairingGuidance"
        when: windowShown

        // Unchanged source text: its existing translations in app/languages still apply.
        readonly property string pinSentence:
            "Please enter 1234 on your host PC. This dialog will close when pairing is completed."

        function init() {
            stackView.push(pcPage, {}, StackView.Immediate)
            tryCompare(stackView, "depth", 1)
            var pc = stackView.currentItem
            pc.computerModel.setProperty(0, "paired", false)
            pc.computerModel.pairCount = 0
            pc.computerModel.lastPairPin = ""
        }
        function cleanup() {
            var pc = stackView.currentItem
            var dialog = pairDialog(pc)
            if (dialog && dialog.visible) {
                dialog.close()
                tryCompare(dialog, "visible", false)
            }
            stackView.clear(StackView.Immediate)
            wait(20)
        }

        // The PIN dialog is the PcView popup with a "pin" property.
        function pairDialog(pc) {
            if (!pc) return null
            for (var i = 0; i < pc.data.length; i++) {
                var o = pc.data[i]
                if (o && o.pin !== undefined && o.open !== undefined) return o
            }
            return null
        }
        function dialogLabel(item) {
            if (!item) return null
            if (item.dialogText !== undefined) return item
            for (var i = 0; i < item.children.length; i++) {
                var found = dialogLabel(item.children[i])
                if (found) return found
            }
            return null
        }
        // Exercise the keys emitted by SdlGamepadKeyNavigation on the real dashboard.
        function test_controllerSelectsSecondHostAfterMenuCancel() {
            var pc = stackView.currentItem
            var hosts = pc.computerModel
            hosts.setProperty(0, "paired", true)
            hosts.append({name: "Office", online: true, paired: false, serverSupported: true})
            pc.forceActiveFocus()
            pc.currentIndex = 0
            tryCompare(pc, "count", 2)
            keyClick(Qt.Key_Right)
            tryCompare(pc, "currentIndex", 1)
            tryVerify(function() { return pc.currentItem && pc.currentItem.pcContextMenu })
            var menu = pc.currentItem.pcContextMenu
            keyClick(Qt.Key_Menu)
            tryCompare(menu, "opened", true)
            console.log("Menu focus", window.Window.window.activeFocusItem, pc.activeFocus, pc.currentItem.focus)
            keyClick(Qt.Key_Escape)
            tryCompare(menu, "visible", false)
            // Qt 6.2 can hide the popup before it finishes restoring key focus.
            console.log("After cancel", window.Window.window.activeFocusItem, pc.activeFocus, pc.currentItem.focus, menu.initiator === pc.currentItem)
            tryCompare(pc.currentItem, "activeFocus", true)
            compare(hosts.pairCount, 0)
            compare(pc.currentIndex, 1)
            keyClick(Qt.Key_Left)
            tryCompare(pc, "currentIndex", 0)
            keyClick(Qt.Key_Right)
            tryCompare(pc, "currentIndex", 1)
            keyClick(Qt.Key_Return)
            tryCompare(pairDialog(pc), "opened", true)
            compare(hosts.pairCount, 1)
            compare(hosts.lastPairIndex, 1)
            compare(hosts.checkCount, 0)
        }

        function openByKeyboard() {
            var pc = stackView.currentItem
            pc.forceActiveFocus()
            pc.currentIndex = 0
            tryVerify(function() { return pc.currentItem !== null })
            keyClick(Qt.Key_Return)
            var dialog = pairDialog(pc)
            verify(dialog !== null)
            tryCompare(dialog, "opened", true)
            return dialog
        }
        function paragraphs(dialog) {
            return dialog.text.split("\n\n")
        }

        function test_clickingUnpairedHostStartsPairingWithPin() {
            var pc = stackView.currentItem
            var tile = pc.itemAtIndex(0)
            verify(tile !== null)
            mouseClick(tile)
            var dialog = pairDialog(pc)
            tryCompare(dialog, "opened", true)
            compare(pc.computerModel.pairCount, 1)
            compare(pc.computerModel.lastPairPin, "1234")
            compare(dialog.pin, "1234")
        }
        function test_pinGuidanceStaysFirstAndUnchanged() {
            var dialog = openByKeyboard()
            var p = paragraphs(dialog)
            compare(p[0], pinSentence)
        }
        function test_vibebeamWebUiIsTheFirstOption() {
            var dialog = openByKeyboard()
            var p = paragraphs(dialog)
            verify(p.length >= 2, "expected guidance after the PIN sentence")
            verify(p[1].indexOf("Vibebeam web UI") >= 0, "first option: " + p[1])
            verify(p[1].indexOf("PIN") >= 0, "first option must say where the PIN goes: " + p[1])
            verify(p[1].indexOf("Sunshine") < 0 && p[1].indexOf("Apollo") < 0,
                   "Vibebeam option stands on its own: " + p[1])
        }
        function test_sunshineAndApolloAreAlternativesAfterVibebeam() {
            var dialog = openByKeyboard()
            var t = dialog.text
            var v = t.indexOf("Vibebeam")
            var s = t.indexOf("Sunshine")
            var a = t.indexOf("Apollo")
            verify(v > 0, t)
            verify(s > v, "Sunshine after Vibebeam: " + t)
            verify(a > v, "Apollo after Vibebeam: " + t)
            verify(t.indexOf("If your host PC is running Sunshine, navigate to the Sunshine web UI") < 0,
                   "old Sunshine-only wording is gone")
        }
        function test_cancelHasFocusAndEscapeReturnsToHosts() {
            var pc = stackView.currentItem
            var dialog = openByKeyboard()
            var cancel = dialog.footer.itemAt(dialog.footer.count - 1)
            tryCompare(cancel, "activeFocus", true)
            keyClick(Qt.Key_Escape)
            tryCompare(dialog, "visible", false)
            tryCompare(pc, "activeFocus", true)
            compare(stackView.depth, 1)
            compare(pc.computerModel.pairCount, 1)   // no second pairing attempt
        }
        function test_cancelButtonByKeyboardClosesDialog() {
            var pc = stackView.currentItem
            var dialog = openByKeyboard()
            var cancel = dialog.footer.itemAt(dialog.footer.count - 1)
            tryCompare(cancel, "activeFocus", true)
            keyClick(Qt.Key_Return)
            tryCompare(dialog, "visible", false)
            tryCompare(pc, "activeFocus", true)
        }
        function test_pairingCompletedClosesDialog() {
            var pc = stackView.currentItem
            var dialog = openByKeyboard()
            pc.computerModel.pairingCompleted(undefined)
            tryCompare(dialog, "visible", false)
        }

        function test_guidanceFitsInDialog_data() {
            return [
                { tag: "1280x800", w: 1280, h: 800 },
                { tag: "1920x1080", w: 1920, h: 1080 }
            ]
        }
        function test_guidanceFitsInDialog(data) {
            window.width = data.w
            window.height = data.h
            window.Window.window.width = data.w
            window.Window.window.height = data.h
            var dialog = openByKeyboard()
            var label = dialogLabel(dialog.contentItem)
            verify(label !== null)
            waitForRendering(label)
            verify(!label.truncated, "guidance must not be elided")
            verify(label.width <= 400.5)
            verify(label.contentHeight <= label.height + 0.5)
            var l = label.mapToItem(window, 0, 0)
            var d = dialog.contentItem.mapToItem(window, 0, 0)
            verify(l.x >= d.x && l.x + label.width <= d.x + dialog.contentItem.width + 0.5)
            verify(l.y >= 0 && l.y + label.height <= data.h)
            var b = dialog.footer.mapToItem(window, 0, 0)
            verify(b.y >= l.y + label.height, "buttons below the guidance")
            verify(b.y + dialog.footer.height <= data.h)
            console.log("layout " + data.tag + ": label " + Math.round(l.x) + "," + Math.round(l.y) + " " +
                        label.width.toFixed(1) + "x" + label.height.toFixed(1) + " lines " + label.lineCount +
                        "; dialog " + dialog.x.toFixed(0) + "," + dialog.y.toFixed(0) + " " +
                        dialog.width.toFixed(1) + "x" + dialog.height.toFixed(1) +
                        "; footer y " + b.y.toFixed(1))
        }
    }
}
