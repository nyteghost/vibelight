import QtQuick 2.9
import QtQuick.Window 2.2
import QtTest 1.2
import "../../app/gui"

Item {
    id: stackView
    width: 640
    height: 480
    QtObject {
        id: storage
        property int saves: 0
        property var savedValues
        property string savedHost: ""
        property bool savedEnabled: false
        property string failure: ""
        function saveProfileForComputer(uuid, values, enabled) {
            saves++
            savedHost = uuid
            savedValues = values
            savedEnabled = enabled
            return failure
        }
    }
    HostProfileDialog { id: editor; profileModel: storage }
    TestCase {
        name: "HostProfileEditor"
        when: windowShown
        function profile() {
            return { uuid: "host-A", name: "My PC", monitor: "", enabled: true, invalid: false,
                width: 1920, height: 1080, fps: 60, bitrateKbps: 20000, adaptiveBitrate: true }
        }
        property var defaultLocale
        function bitrateField() {
            var field = findChild(editor, "profileBitrate")
            verify(field !== null, "bitrate field has objectName profileBitrate")
            return field
        }
        function profileWith(changes) {
            var result = profile()
            for (var key in changes) result[key] = changes[key]
            return result
        }
        function reopen(changes) {
            editor.close()
            tryCompare(editor, "visible", false)
            editor.edit(profileWith(changes))
            tryCompare(editor, "visible", true)
        }
        function saveTyped(text) {
            bitrateField().contentItem.text = text
            editor.saveProfile()
        }
        function initTestCase() {
            defaultLocale = editor.locale
        }
        function init() {
            storage.saves = 0
            storage.failure = ""
            storage.savedValues = undefined
            if ("globalBitrateKbps" in editor) editor.globalBitrateKbps = 0
            stackView.Window.window.width = 640
            stackView.Window.window.height = 480
            editor.edit(profile())
            tryCompare(editor, "visible", true)
        }
        function cleanup() {
            var field = findChild(editor, "profileBitrate")
            if (field) field.locale = defaultLocale
            editor.close()
            tryCompare(editor, "visible", false)
        }
        function test_cancelDoesNotSave() {
            editor.reject()
            tryCompare(editor, "visible", false)
            compare(storage.saves, 0)
        }
        function test_typedValueIsSavedWithoutEnter() {
            var field = findChild(editor, "profileFrameRate")
            verify(field !== null)
            field.contentItem.text = "120"
            editor.saveProfile()
            tryCompare(editor, "visible", false)
            compare(storage.saves, 1)
            compare(storage.savedHost, "host-A")
            compare(storage.savedValues.fps, 120)
            compare(storage.savedValues.bitrateKbps, 20000)
            verify(storage.savedEnabled)
        }
        function test_badInputStaysOpenWithoutWrite() {
            var field = findChild(editor, "profileFrameRate")
            field.contentItem.text = "not a number"
            editor.saveProfile()
            compare(storage.saves, 0)
            verify(editor.visible)
            verify(editor.problem.length > 0)
        }
        function test_storageFailureKeepsDraft() {
            storage.failure = "Storage unavailable"
            editor.saveProfile()
            verify(editor.visible)
            compare(editor.problem, storage.failure)
        }
        // Storage keeps integer kbps; the editor shows and accepts Mbps.
        function test_storedKbpsShowsAsMbpsAndSavesUnchanged_data() {
            return [
                { tag: "whole", kbps: 20000, text: "20" },
                { tag: "one kbps above whole", kbps: 20001, text: "20.001" },
                { tag: "fractional 12.345", kbps: 12345, text: "12.345" },
                { tag: "tenths", kbps: 20500, text: "20.5" },
                { tag: "hundredths", kbps: 20250, text: "20.25" },
                { tag: "minimum", kbps: 500, text: "0.5" },
                { tag: "below one Mbps", kbps: 999, text: "0.999" },
                { tag: "maximum", kbps: 150000, text: "150" },
                { tag: "just below maximum", kbps: 149999, text: "149.999" }
            ]
        }
        function test_storedKbpsShowsAsMbpsAndSavesUnchanged(data) {
            reopen({ bitrateKbps: data.kbps })
            var field = bitrateField()
            compare(field.value, data.kbps)
            compare(field.contentItem.text, data.text)
            editor.saveProfile()
            tryCompare(editor, "visible", false)
            compare(storage.saves, 1)
            compare(storage.savedValues.bitrateKbps, data.kbps)
            verify(Math.floor(storage.savedValues.bitrateKbps) === storage.savedValues.bitrateKbps)
        }
        function test_typedMbpsSavesExactKbps_data() {
            return [
                { tag: "12.345", text: "12.345", kbps: 12345 },
                { tag: "whole", text: "35", kbps: 35000 },
                { tag: "tenths", text: "20.1", kbps: 20100 },
                { tag: "trailing zeros", text: "20.100", kbps: 20100 },
                { tag: "minimum", text: "0.5", kbps: 500 },
                { tag: "maximum", text: "150", kbps: 150000 },
                { tag: "maximum with decimals", text: "150.000", kbps: 150000 },
                { tag: "surrounding spaces", text: " 12.345 ", kbps: 12345 },
                { tag: "float edge 0.7", text: "0.7", kbps: 700 },
                { tag: "float edge 4.35", text: "4.35", kbps: 4350 },
                { tag: "float edge 1.005", text: "1.005", kbps: 1005 },
                { tag: "149.999", text: "149.999", kbps: 149999 }
            ]
        }
        function test_typedMbpsSavesExactKbps(data) {
            saveTyped(data.text)
            tryCompare(editor, "visible", false)
            compare(storage.saves, 1)
            compare(storage.savedValues.bitrateKbps, data.kbps)
            verify(Math.floor(storage.savedValues.bitrateKbps) === storage.savedValues.bitrateKbps)
        }
        function test_invalidMbpsStaysOpenWithoutWrite_data() {
            return [
                { tag: "empty", text: "" },
                { tag: "letters", text: "fast" },
                { tag: "finer than one kbps", text: "12.3456" },
                { tag: "half a kbps", text: "0.5005" },
                { tag: "below minimum", text: "0.499" },
                { tag: "zero", text: "0" },
                { tag: "negative", text: "-20" },
                { tag: "above maximum", text: "150.001" },
                { tag: "kbps typed into the Mbps field", text: "20000" },
                { tag: "two decimal points", text: "12.3.4" },
                { tag: "unit suffix", text: "20 Mbps" },
                { tag: "infinity", text: "Infinity" }
            ]
        }
        function test_invalidMbpsStaysOpenWithoutWrite(data) {
            saveTyped(data.text)
            compare(storage.saves, 0)
            verify(editor.visible)
            verify(editor.problem.length > 0)
        }
        function test_invalidMbpsIgnoredWhenProfileOff() {
            reopen({ enabled: false, bitrateKbps: 20001 })
            saveTyped("fast")
            tryCompare(editor, "visible", false)
            compare(storage.saves, 1)
            verify(!storage.savedEnabled)
        }
        function test_reopenDiscardsUncommittedMbpsText() {
            bitrateField().contentItem.text = "99.5"
            reopen({ bitrateKbps: 12345 })
            compare(bitrateField().contentItem.text, "12.345")
        }
        function test_stepButtonsMoveHalfMbps() {
            reopen({ bitrateKbps: 20001 })
            var field = bitrateField()
            field.increase()
            compare(field.value, 20501)
            compare(field.contentItem.text, "20.501")
            editor.saveProfile()
            tryCompare(editor, "visible", false)
            compare(storage.savedValues.bitrateKbps, 20501)
            reopen({ bitrateKbps: 150000 })
            field.increase()
            compare(field.value, 150000)
            compare(field.contentItem.text, "150")
            field.decrease()
            compare(field.contentItem.text, "149.5")
        }
        function test_stepAfterReopenSavesSteppedValue() {
            // Reopening resets typed text; stepping afterwards must still update what Save reads.
            var frameRate = findChild(editor, "profileFrameRate")
            frameRate.contentItem.text = "75"
            reopen({})
            frameRate.increase()
            compare(frameRate.contentItem.text, "61")
            editor.saveProfile()
            tryCompare(editor, "visible", false)
            compare(storage.savedValues.fps, 61)
        }
        function typeInto(field, keys) {
            field.contentItem.forceActiveFocus()
            field.contentItem.selectAll()
            for (var i = 0; i < keys.length; i++) keyClick(keys[i])
        }
        function test_keyboardTypingAcceptsMbpsDecimals() {
            var field = bitrateField()
            typeInto(field, "12.3456")
            compare(field.contentItem.text, "12.345", "validator stops at three decimals")
            keyClick(Qt.Key_Return)
            compare(field.value, 12345)
            compare(field.contentItem.text, "12.345")
            editor.saveProfile()
            tryCompare(editor, "visible", false)
            compare(storage.savedValues.bitrateKbps, 12345)
        }
        function test_keyboardTypingUsesLocaleComma() {
            var field = bitrateField()
            field.locale = Qt.locale("de_DE")
            reopen({})
            typeInto(field, "0,75")
            keyClick(Qt.Key_Return)
            compare(field.value, 750)
            compare(field.contentItem.text, "0,75")
            keyClick(Qt.Key_Up)
            compare(field.contentItem.text, "1,25")
            editor.saveProfile()
            tryCompare(editor, "visible", false)
            compare(storage.savedValues.bitrateKbps, 1250)
        }
        function test_onScreenKeyboardOffersDecimalPoint() {
            var field = bitrateField()
            verify(field.contentItem.inputMethodHints & Qt.ImhFormattedNumbersOnly)
            verify(!(field.contentItem.inputMethodHints & Qt.ImhDigitsOnly))
        }
        function test_localeDecimalComma() {
            var field = bitrateField()
            field.locale = Qt.locale("de_DE")
            reopen({ bitrateKbps: 12345 })
            compare(field.contentItem.text, "12,345")
            editor.saveProfile()
            tryCompare(editor, "visible", false)
            compare(storage.savedValues.bitrateKbps, 12345)
            reopen({ bitrateKbps: 20000 })
            saveTyped("0,5")
            tryCompare(editor, "visible", false)
            compare(storage.savedValues.bitrateKbps, 500)
        }
        function test_localeRejectsAmbiguousSeparator() {
            // In German "12.345" is twelve thousand, never 12.345 Mbps.
            bitrateField().locale = Qt.locale("de_DE")
            reopen({ bitrateKbps: 20000 })
            saveTyped("12.345")
            compare(storage.saves, 0)
            verify(editor.visible)
            verify(editor.problem.length > 0)
        }
        function test_inheritedGlobalValueShownInMbps() {
            // A PC without a profile shows the global values and saves them disabled.
            editor.globalBitrateKbps = 20001
            reopen({ enabled: false, bitrateKbps: 20001 })
            var field = bitrateField()
            compare(field.contentItem.text, "20.001")
            verify(!field.enabled)
            editor.saveProfile()
            tryCompare(editor, "visible", false)
            verify(!storage.savedEnabled)
            compare(storage.savedValues.bitrateKbps, 20001)
        }
        function test_labelsSeparateHostCeilingFromGlobalTarget() {
            var label = findChild(editor, "profileBitrateLabel")
            var hint = findChild(editor, "profileBitrateHint")
            verify(label !== null && hint !== null)
            verify("globalBitrateKbps" in editor, "PcView passes the global target in")
            verify(label.text.indexOf("Mbps") >= 0, label.text)
            verify(label.text.indexOf("kbps") < 0, label.text)
            verify(label.text.indexOf("ceiling") >= 0, label.text)
            verify(label.text.indexOf("this PC") >= 0, label.text)
            verify(bitrateField().Accessible.name.indexOf("Mbps") >= 0)
            verify(hint.text.indexOf("0.5") >= 0 && hint.text.indexOf("150") >= 0, hint.text)
            verify(hint.text.indexOf("global") >= 0, hint.text)
            verify(hint.text.indexOf("target") >= 0, hint.text)
            editor.globalBitrateKbps = 12345
            verify(hint.text.indexOf("12.345 Mbps") >= 0, hint.text)
            bitrateField().locale = Qt.locale("de_DE")
            verify(hint.text.indexOf("12,345 Mbps") >= 0, hint.text)
            verify(hint.text.indexOf("0,5") >= 0, hint.text)
        }
        function test_twoSizeLayout_data() {
            return [ { tag: "1280x800", w: 1280, h: 800 }, { tag: "1920x1080", w: 1920, h: 1080 } ]
        }
        function test_twoSizeLayout(data) {
            stackView.Window.window.width = data.w
            stackView.Window.window.height = data.h
            editor.globalBitrateKbps = 149999
            reopen({ bitrateKbps: 149999 })
            waitForRendering(stackView)
            var field = bitrateField()
            var label = findChild(editor, "profileBitrateLabel")
            var hint = findChild(editor, "profileBitrateHint")
            verify(label !== null && hint !== null)
            var f = field.mapToItem(editor.contentItem, 0, 0)
            var l = label.mapToItem(editor.contentItem, 0, 0)
            var h = hint.mapToItem(editor.contentItem, 0, 0)
            verify(f.x + field.width <= editor.contentItem.width + 0.5, "field inside dialog")
            verify(l.x + label.width <= f.x + 0.5, "label left of the field")
            verify(label.contentWidth <= label.width + 0.5, "label not clipped")
            verify(field.contentItem.contentWidth <= field.contentItem.width + 0.5, "149.999 fits")
            verify(h.y >= f.y + field.height - 0.5, "hint below the field")
            verify(h.x + hint.width <= editor.contentItem.width + 0.5, "hint inside dialog")
            verify(hint.contentWidth <= hint.width + 0.5, "hint wraps inside its width")
            verify(editor.width <= data.w && editor.height <= data.h)
        }
        function test_narrowShortWindowKeepsSaveReachable() {
            stackView.Window.window.width = 320
            stackView.Window.window.height = 360
            wait(50)
            verify(editor.width <= stackView.Window.window.width)
            verify(editor.height <= stackView.Window.window.height)
            verify(editor.footer !== null)
            editor.saveProfile()
            tryCompare(editor, "visible", false)
            compare(storage.saves, 1)
        }
    }
}
