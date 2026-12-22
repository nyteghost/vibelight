import QtQuick 2.9
import QtQuick.Controls 2.5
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
    // The real values come from StreamingPreferences and are tested in tst_vrrpreferences.
    QtObject {
        id: presetValues
        function qualityPresets(width, height, refreshHz) {
            var scale = width === 1920 && height === 1080 ? 1 : 2
            return [{ fps: Math.min(120, refreshHz), bitrateKbps: 28000 * scale, yuv444: 0, vrrMode: 2 },
                    { fps: 60, bitrateKbps: 20000 * scale, yuv444: 0, vrrMode: 1 },
                    { fps: 60, bitrateKbps: 40000 * scale, yuv444: 1, vrrMode: 0 }]
        }
    }
    HostProfileDialog { id: editor; profileModel: storage; presetSource: presetValues; refreshHz: 144 }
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
        function item(name) {
            var found = findChild(editor, name)
            verify(found !== null, name)
            return found
        }
        function presetButton(name) { // findChild cannot see items made by a Repeater.
            return item("presetButtons").children[["Gaming", "Balanced", "Quality"].indexOf(name)]
        }
        function test_presetFillsProfile_data() {
            return [
                { tag: "Gaming", fps: 120, kbps: 28000, yuv444: 0, vrrMode: 2 },
                { tag: "Balanced", fps: 60, kbps: 20000, yuv444: 0, vrrMode: 1 },
                { tag: "Quality", fps: 60, kbps: 40000, yuv444: 1, vrrMode: 0 }
            ]
        }
        function test_presetFillsProfile(data) {
            openAt(1280, 900, { enabled: false, bitrateKbps: 85000 })
            verify(!presetButton(data.tag).checked)
            mouseClick(presetButton(data.tag))
            verify(presetButton(data.tag).checked)
            compare(editor.currentPreset, ["Gaming", "Balanced", "Quality"].indexOf(data.tag))
            compare(item("presetBitrateChange").text, "Bitrate: 85 → " + data.kbps / 1000 + " Mbps")
            compare(storage.saves, 0, "nothing is saved before Save")
            editor.saveProfile()
            tryCompare(editor, "visible", false)
            verify(storage.savedEnabled)
            compare(storage.savedValues.fps, data.fps)
            compare(storage.savedValues.bitrateKbps, data.kbps)
            compare(storage.savedValues.yuv444, data.yuv444)
            compare(storage.savedValues.vrrMode, data.vrrMode)
            compare(storage.savedValues.width, 1920)
            compare(storage.savedValues.height, 1080)
            compare(storage.savedValues.adaptiveBitrate, true)
        }
        function test_presetReplacesTypedDraft() {
            findChild(editor, "profileFrameRate").contentItem.text = "not a number"
            bitrateField().contentItem.text = "999"
            editor.applyPreset(1)
            editor.saveProfile()
            compare(storage.savedValues.fps, 60)
            compare(storage.savedValues.bitrateKbps, 20000)
        }
        function test_presetCanBeCancelled() {
            editor.applyPreset(0)
            editor.reject()
            tryCompare(editor, "visible", false)
            compare(storage.saves, 0)
            editor.edit(profile())
            compare(editor.currentPreset, -1)
            compare(findChild(editor, "profileFrameRate").value, 60)
        }
        function test_savedPresetIsRecognisedUntilEdited() {
            reopen({ fps: 60, bitrateKbps: 40000, yuv444: 1, vrrMode: 0 })
            compare(editor.currentPreset, 2)
            compare(item("presetStatus").text, "Preset: Quality")
            verify(!item("presetBitrateChange").visible)
            bitrateField().contentItem.text = "41"
            compare(editor.currentPreset, -1)
            compare(item("presetStatus").text, "Preset: Custom")
            verify(!presetButton("Quality").checked)
            bitrateField().contentItem.text = "40"
            compare(editor.currentPreset, 2)
            // The recommended bitrate depends on the size.
            item("profileWidth").contentItem.text = "2560"
            compare(editor.currentPreset, -1)
        }
        function test_clickingTheActivePresetKeepsItSelected() {
            openAt(1280, 900, {})
            mouseClick(presetButton("Gaming"))
            mouseClick(presetButton("Gaming"))
            verify(presetButton("Gaming").checked)
            compare(editor.currentPreset, 0)
        }
        function test_lockedBitrateIsKept() {
            reopen({ bitrateKbps: 85000, bitrateLocked: true })
            verify(item("presetLocked").visible)
            editor.applyPreset(0)
            compare(editor.currentPreset, 0)
            compare(bitrateField().value, 85000)
            verify(!item("presetBitrateChange").visible)
            editor.saveProfile()
            compare(storage.savedValues.bitrateKbps, 85000)
            compare(storage.savedValues.fps, 120)
        }
        function test_oldProfileKeepsGlobalColorAndTiming() {
            verify(!item("presetLocked").visible)
            compare(item("profileColor").currentIndex, 0)
            compare(item("profileTiming").currentIndex, 0)
            editor.saveProfile()
            compare(storage.savedValues.yuv444, -1)
            compare(storage.savedValues.vrrMode, -1)
        }
        function test_colorAndTimingCanBeChosenByHand_data() {
            return [{ tag: "lowest delay", index: 1, mode: 2 }, { tag: "balanced", index: 2, mode: 1 },
                    { tag: "smoothest", index: 3, mode: 0 }]
        }
        function test_colorAndTimingCanBeChosenByHand(data) {
            item("profileColor").currentIndex = 2
            item("profileTiming").currentIndex = data.index
            editor.saveProfile()
            compare(storage.savedValues.yuv444, 1)
            compare(storage.savedValues.vrrMode, data.mode)
            reopen({ yuv444: 1, vrrMode: data.mode })
            compare(item("profileTiming").currentIndex, data.index)
        }
        function test_presetNeedsAValidSize() {
            item("profileWidth").contentItem.text = "wide"
            editor.applyPreset(0)
            verify(editor.problem.length > 0)
            compare(findChild(editor, "profileFrameRate").value, 60)
            compare(item("profileColor").currentIndex, 0)
            compare(editor.currentPreset, -1)
        }
        function test_presetButtonsWorkFromTheKeyboard() {
            openAt(1280, 900, {})
            presetButton("Gaming").forceActiveFocus()
            keyClick(Qt.Key_Space)
            compare(editor.currentPreset, 0)
            keyClick(Qt.Key_Tab)
            verify(presetButton("Balanced").activeFocus)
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
        // Qt 6.11 does not expose increase() through this QML import.
        function stepField(field, key) {
            field.contentItem.forceActiveFocus()
            keyClick(key)
        }
        function test_stepKeysMoveHalfMbps() {
            reopen({ bitrateKbps: 20001 })
            var field = bitrateField()
            stepField(field, Qt.Key_Up)
            compare(field.value, 20501)
            compare(field.contentItem.text, "20.501")
            editor.saveProfile()
            tryCompare(editor, "visible", false)
            compare(storage.savedValues.bitrateKbps, 20501)
            reopen({ bitrateKbps: 150000 })
            stepField(field, Qt.Key_Up)
            compare(field.value, 150000)
            compare(field.contentItem.text, "150")
            stepField(field, Qt.Key_Down)
            compare(field.contentItem.text, "149.5")
        }
        function test_stepAfterReopenSavesSteppedValue() {
            // Reopening resets typed text; stepping afterwards must still update what Save reads.
            var frameRate = findChild(editor, "profileFrameRate")
            frameRate.contentItem.text = "75"
            reopen({})
            stepField(frameRate, Qt.Key_Up)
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
        function saveButton() {
            for (var i = 0; i < editor.footer.count; i++) {
                var button = editor.footer.itemAt(i)
                if (button && button.text === "Save") return button
            }
            fail("Save button not found")
        }
        // Real keystrokes; an empty input clears the field with Backspace.
        function typeMbps(field, text) {
            typeInto(field, text)
            if (!text) keyClick(Qt.Key_Backspace)
            compare(field.contentItem.text, text, "typed text reached the field")
        }
        // The dialog's button row (a ListView in some styles) lays out in its
        // polish pass, which can still be pending after opened = true; until
        // then Save sits outside the dialog and a click at its centre hits
        // nothing. Wait for that polish, then require Save's centre to lie in
        // the button row and in the window before any click.
        function readySaveButton() {
            var row = editor.footer
            verify(row !== null, "dialog has a button row")
            if (row.contentItem) verify(waitForItemPolished(row.contentItem), "dialog buttons laid out")
            verify(waitForItemPolished(row), "dialog button row laid out")
            var button = saveButton()
            verify(button.visible && button.enabled)
            var inRow = button.mapToItem(row, button.width / 2, button.height / 2)
            verify(inRow.x > 0 && inRow.y > 0 && inRow.x < row.width && inRow.y < row.height,
                   "Save inside the dialog button row")
            var win = stackView.Window.window
            var p = button.mapToItem(null, button.width / 2, button.height / 2)
            verify(p.x > 0 && p.y > 0 && p.x < win.width && p.y < win.height, "Save clickable inside the window")
            return button
        }
        // A real mouse press moves focus to Save before onClicked runs, so the
        // SpinBox commits its text first. Nothing may clamp the draft there.
        function clickSave() {
            mouseClick(readySaveButton())
            wait(0)
        }
        // Opens the editor in a window large enough for Save to be clicked.
        // A window resize reaches the overlay (and so the dialog's size and
        // position) only when the queued resize event is delivered, which can
        // be after opened = true. Deliver the queued events (one event pass,
        // not a timed sleep), confirm the overlay has the new size, then open.
        function openAt(width, height, changes) {
            editor.close()
            tryCompare(editor, "visible", false)
            stackView.Window.window.width = width
            stackView.Window.window.height = height
            wait(0)
            tryCompare(Overlay.overlay, "width", width, 5000, "overlay follows the window width")
            tryCompare(Overlay.overlay, "height", height, 5000, "overlay follows the window height")
            editor.edit(profileWith(changes || {}))
            tryCompare(editor, "opened", true)
            readySaveButton()
        }
        function test_outOfRangeMbpsSurvivesFocusLoss_data() {
            var inputs = [
                { name: "zero", text: "0" },
                { name: "below minimum", text: "0.499" },
                { name: "tenths below minimum", text: "0.4" },
                { name: "just above maximum", text: "150.001" },
                { name: "whole above maximum", text: "151" },
                { name: "empty", text: "" }
            ]
            var rows = []
            var ways = ["click Save", "Tab then click Save", "Return then click Save"]
            for (var w = 0; w < ways.length; w++)
                for (var i = 0; i < inputs.length; i++)
                    rows.push({ tag: inputs[i].name + ", " + ways[w], text: inputs[i].text, way: ways[w] })
            return rows
        }
        function test_outOfRangeMbpsSurvivesFocusLoss(data) {
            openAt(1280, 800)
            var field = bitrateField()
            typeMbps(field, data.text)
            if (data.way.indexOf("Tab") === 0) {
                keyClick(Qt.Key_Tab)
                verify(!field.contentItem.activeFocus, "Tab moved focus away")
            } else if (data.way.indexOf("Return") === 0) {
                keyClick(Qt.Key_Return)
            }
            compare(field.contentItem.text, data.text, "focus change kept the draft, not a clamped value")
            compare(field.value, 20000, "draft not committed")
            clickSave()
            compare(storage.saves, 0, "no write for an out-of-range draft")
            verify(editor.visible)
            verify(editor.problem.length > 0, "problem shown")
            compare(field.contentItem.text, data.text, "still correctable after Save")
            compare(field.value, 20000)
            // Correcting the draft clears the problem before saving again.
            typeMbps(field, "12.345")
            compare(editor.problem, "", "problem cleared on correction")
            clickSave()
            tryCompare(editor, "visible", false)
            compare(storage.saves, 1)
            compare(storage.savedValues.bitrateKbps, 12345)
            verify(storage.savedEnabled)
        }
        function test_correctionMustBeValidToClearProblem() {
            openAt(1280, 800)
            var field = bitrateField()
            typeMbps(field, "0.499")
            clickSave()
            var problem = editor.problem
            verify(problem.length > 0)
            field.contentItem.forceActiveFocus()
            field.contentItem.cursorPosition = field.contentItem.text.length
            keyClick(Qt.Key_Backspace)
            compare(field.contentItem.text, "0.49")
            compare(editor.problem, problem, "still invalid, still explained")
            clickSave()
            compare(storage.saves, 0)
            compare(field.contentItem.text, "0.49")
        }
        function test_invalidProfileMessageKeptWhileEditingBitrate() {
            reopen({ invalid: true })
            var problem = editor.problem
            verify(problem.length > 0)
            typeMbps(bitrateField(), "12.345")
            compare(editor.problem, problem, "only the range message clears on correction")
        }
        function test_validMbpsSavedExactlyByMouseClick_data() {
            return [
                { tag: "12.345 en_US", locale: "en_US", text: "12.345", kbps: 12345 },
                { tag: "12,345 de_DE", locale: "de_DE", text: "12,345", kbps: 12345 },
                { tag: "minimum 0.5", locale: "en_US", text: "0.5", kbps: 500 },
                { tag: "maximum 150", locale: "en_US", text: "150", kbps: 150000 },
                { tag: "maximum 150 after Return", locale: "en_US", text: "150", kbps: 150000, ret: true },
                { tag: "149.999 after Tab", locale: "en_US", text: "149.999", kbps: 149999, tab: true },
                { tag: "12,345 de_DE after Tab", locale: "de_DE", text: "12,345", kbps: 12345, tab: true },
                { tag: "0.5 after Return", locale: "en_US", text: "0.5", kbps: 500, ret: true }
            ]
        }
        function test_validMbpsSavedExactlyByMouseClick(data) {
            var field = bitrateField()
            field.locale = Qt.locale(data.locale)
            openAt(1280, 800)
            typeMbps(field, data.text)
            if (data.tab) keyClick(Qt.Key_Tab)
            if (data.ret) keyClick(Qt.Key_Return)
            if (data.tab || data.ret) compare(field.value, data.kbps, "valid draft committed")
            clickSave()
            tryCompare(editor, "visible", false)
            compare(storage.saves, 1)
            compare(storage.savedValues.bitrateKbps, data.kbps)
        }
        function test_cancelAfterRejectedDraftWritesNothing() {
            openAt(1280, 800)
            var field = bitrateField()
            typeMbps(field, "151")
            clickSave()
            compare(storage.saves, 0)
            verify(editor.problem.length > 0, "Save was clicked and rejected the draft")
            editor.reject()
            tryCompare(editor, "visible", false)
            compare(storage.saves, 0)
            editor.edit(profile())
            tryCompare(editor, "visible", true)
            compare(field.contentItem.text, "20", "reopen shows the stored value")
            compare(editor.problem, "")
        }
        function test_stepAfterRejectedDraftSavesSteppedValue() {
            openAt(1280, 800)
            var field = bitrateField()
            typeMbps(field, "0")
            clickSave()
            compare(storage.saves, 0)
            verify(editor.problem.length > 0, "Save was clicked and rejected the draft")
            stepField(field, Qt.Key_Up)
            compare(field.contentItem.text, "20.5")
            compare(editor.problem, "", "stepping to a valid value is a correction")
            clickSave()
            tryCompare(editor, "visible", false)
            compare(storage.savedValues.bitrateKbps, 20500)
        }
        function findByText(item, text) {
            if (item.text === text) return item
            var kids = item.children
            for (var i = 0; i < kids.length; i++) {
                var found = findByText(kids[i], text)
                if (found) return found
            }
            return null
        }
        function test_turningProfileOffAfterInvalidDraftSavesDisabled() {
            // The store drops the values of a disabled profile; Save must still
            // not turn the draft into a clamped number on the way.
            openAt(1280, 800)
            var field = bitrateField()
            typeMbps(field, "151")
            var custom = findByText(editor.contentItem, "Use a custom profile for this PC")
            verify(custom !== null)
            mouseClick(custom)
            verify(!custom.checked)
            verify(!field.enabled)
            compare(field.contentItem.text, "151")
            compare(field.value, 20000)
            clickSave()
            tryCompare(editor, "visible", false)
            compare(storage.saves, 1)
            verify(!storage.savedEnabled)
            verify(storage.savedValues.bitrateKbps !== 150000, "no clamped value passed on")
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
