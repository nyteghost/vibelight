import QtQuick 2.9
import QtQuick.Controls 2.5
import QtQuick.Layouts 1.3

NavigableDialog {
    id: profileDialog
    property var profileModel
    property string hostId: ""
    property string hostName: ""
    property string monitorChoice: ""
    property string problem: ""
    // Global video bitrate target from Settings (kbps); 0 when unknown.
    property int globalBitrateKbps: 0
    readonly property int minBitrateKbps: 500
    readonly property int maxBitrateKbps: 150000 // vibelight::MaxProfileBitrateKbps
    readonly property real hostWindowWidth: Overlay.overlay ? Overlay.overlay.width : (parent ? parent.width : 480)
    readonly property real hostWindowHeight: Overlay.overlay ? Overlay.overlay.height : (parent ? parent.height : 600)
    title: qsTr("Streaming profile")
    width: Math.min(480, Math.max(1, profileDialog.hostWindowWidth - 32))
    closePolicy: Popup.CloseOnEscape

    function bindEditorText(control) {
        // Not displayText: Qt updates it from typed text, so it would bring back a draft.
        control.contentItem.text = Qt.binding(function() { return control.textFromValue(control.value, control.locale) })
    }

    function edit(profile) {
        if (!profile.uuid) return
        hostId = profile.uuid
        hostName = profile.name
        monitorChoice = profile.monitor || qsTr("Host default")
        custom.checked = profile.enabled
        videoWidth.value = profile.width
        videoHeight.value = profile.height
        frameRate.value = profile.fps
        bitrate.value = profile.bitrateKbps
        adaptive.checked = profile.adaptiveBitrate
        // Reset uncommitted editor text even if its numeric value did not change, then
        // re-bind it so step buttons and arrow keys keep updating the text Save reads.
        var controls = [videoWidth, videoHeight, frameRate, bitrate]
        for (var i = 0; i < controls.length; i++) bindEditorText(controls[i])
        problem = profile.invalid ? qsTr("The saved profile is invalid or from an unsupported version. Global defaults will be used until you explicitly save a replacement.") : ""
        open()
        custom.forceActiveFocus()
    }

    // The profile stores whole kbps; the editor shows Mbps with up to three
    // decimals so every stored value round-trips exactly.
    function mbpsText(kbps, locale) {
        var decimals = kbps % 1000 === 0 ? 0 : kbps % 100 === 0 ? 1 : kbps % 10 === 0 ? 2 : 3
        return Number(kbps / 1000).toLocaleString(locale, "f", decimals)
    }

    // Returns whole kbps, or NaN when the text is not a number in the locale
    // or is finer than 1 kbps. Range checks stay with the caller.
    function kbpsFromMbpsText(text, locale) {
        try {
            var mbps = Number.fromLocaleString(locale, String(text).trim())
            var kbps = Math.round(mbps * 1000)
            return isFinite(mbps) && Math.abs(mbps * 1000 - kbps) < 1e-6 ? kbps : NaN
        } catch (error) {
            return NaN
        }
    }

    function editedValue(control) {
        try {
            var number = control === bitrate ? kbpsFromMbpsText(control.contentItem.text, control.locale)
                                             : control.valueFromText(control.contentItem.text, control.locale)
            return isFinite(number) && Math.floor(number) === number && number >= control.from && number <= control.to ? number : -1
        } catch (error) {
            return -1
        }
    }

    readonly property string rangeProblem: qsTr("Enter valid numbers within the displayed ranges before saving.")

    function editedValues() {
        return { width: editedValue(videoWidth), height: editedValue(videoHeight),
            fps: editedValue(frameRate), bitrateKbps: editedValue(bitrate), adaptiveBitrate: adaptive.checked }
    }

    function valuesInRange(values) {
        return values.width >= 0 && values.height >= 0 && values.fps >= 0 && values.bitrateKbps >= 0
    }

    function saveProfile() {
        // Read editor text too: clicking Save must not silently use an older value.
        var values = editedValues()
        if (custom.checked && !valuesInRange(values)) {
            problem = rangeProblem
            return
        }
        problem = profileModel.saveProfileForComputer(hostId, values, custom.checked)
        if (!problem) accept()
    }

    contentItem: ScrollView {
        id: scroll
        implicitWidth: 440
        clip: true
        implicitHeight: Math.min(form.implicitHeight, Math.max(160, profileDialog.hostWindowHeight - 190))
        contentWidth: availableWidth
        ColumnLayout {
            id: form
            width: scroll.availableWidth
            spacing: 12
            Label { text: profileDialog.hostName; textFormat: Text.PlainText; font.bold: true; wrapMode: Text.Wrap; Layout.fillWidth: true }
            CheckBox { id: custom; text: qsTr("Use a custom profile for this PC"); Layout.fillWidth: true }
            Label {
                text: qsTr("Save applies to the next new stream launched from the app. Existing streams and reconnects keep their current settings. Other PCs and global defaults are unchanged.")
                wrapMode: Text.Wrap; Layout.fillWidth: true
            }
            GridLayout {
                columns: scroll.availableWidth >= 360 ? 2 : 1; enabled: custom.checked; Layout.fillWidth: true
                Label { text: qsTr("Width (pixels)") }
                SpinBox { id: videoWidth; from: 256; to: 8192; stepSize: 2; editable: true; Layout.fillWidth: true; Accessible.name: qsTr("Profile width") }
                Label { text: qsTr("Height (pixels)") }
                SpinBox { id: videoHeight; from: 256; to: 8192; stepSize: 2; editable: true; Layout.fillWidth: true; Accessible.name: qsTr("Profile height") }
                Label { text: qsTr("Frame rate (FPS)") }
                SpinBox { id: frameRate; objectName: "profileFrameRate"; from: 10; to: 9999; editable: true; Layout.fillWidth: true; Accessible.name: qsTr("Profile frame rate") }
                Label { objectName: "profileBitrateLabel"; text: qsTr("Bitrate ceiling for this PC (Mbps)") }
                SpinBox {
                    id: bitrate
                    objectName: "profileBitrate"
                    from: profileDialog.minBitrateKbps; to: profileDialog.maxBitrateKbps; stepSize: 500; editable: true
                    Layout.fillWidth: true
                    Accessible.name: qsTr("Bitrate ceiling for this PC in Mbps")
                    // The default ImhDigitsOnly can hide the decimal key on on-screen keyboards.
                    inputMethodHints: Qt.ImhFormattedNumbersOnly
                    // value stays in kbps; only the text is in Mbps.
                    textFromValue: function(value, locale) { return profileDialog.mbpsText(value, locale) }
                    // SpinBox commits the text on Return and whenever focus leaves the
                    // field, e.g. on the mouse press on Save before its onClicked runs.
                    // It clamps whatever this returns, so anything Save would reject
                    // keeps the current value; the draft stays visible to correct and
                    // Save reports it instead of writing 0.5 or 150 Mbps.
                    valueFromText: function(text, locale) {
                        var kbps = profileDialog.kbpsFromMbpsText(text, locale)
                        return kbps >= bitrate.from && kbps <= bitrate.to ? kbps : bitrate.value
                    }
                    validator: DoubleValidator {
                        bottom: 0; top: profileDialog.maxBitrateKbps / 1000; decimals: 3
                        notation: DoubleValidator.StandardNotation; locale: bitrate.locale.name
                    }
                    Connections {
                        target: bitrate.contentItem
                        // A corrected draft clears the range message without waiting for Save.
                        function onTextChanged() {
                            if (profileDialog.problem === profileDialog.rangeProblem
                                    && profileDialog.valuesInRange(profileDialog.editedValues()))
                                profileDialog.problem = ""
                        }
                    }
                }
            }
            Label {
                objectName: "profileBitrateHint"
                text: profileDialog.globalBitrateKbps > 0
                    //: %1 and %2 are the allowed range, %3 is the global bitrate from Settings, all in Mbps.
                    ? qsTr("The most this PC's streams may use, from %1 to %2 Mbps. Separate from the global video bitrate target in Settings (now %3 Mbps), which applies when this profile is off.")
                        .arg(profileDialog.mbpsText(profileDialog.minBitrateKbps, bitrate.locale))
                        .arg(profileDialog.mbpsText(profileDialog.maxBitrateKbps, bitrate.locale))
                        .arg(profileDialog.mbpsText(profileDialog.globalBitrateKbps, bitrate.locale))
                    //: %1 and %2 are the allowed range in Mbps.
                    : qsTr("The most this PC's streams may use, from %1 to %2 Mbps. Separate from the global video bitrate target in Settings, which applies when this profile is off.")
                        .arg(profileDialog.mbpsText(profileDialog.minBitrateKbps, bitrate.locale))
                        .arg(profileDialog.mbpsText(profileDialog.maxBitrateKbps, bitrate.locale))
                wrapMode: Text.Wrap; Layout.fillWidth: true
            }
            CheckBox { id: adaptive; enabled: custom.checked; text: qsTr("Adapt bitrate during streaming"); Layout.fillWidth: true }
            Label { text: qsTr("Adaptive bitrate requires a compatible Vibebeam host. Codec, HDR, audio and input controls inherit global settings."); wrapMode: Text.Wrap; Layout.fillWidth: true }
            Label { text: qsTr("Saved monitor: %1").arg(profileDialog.monitorChoice); textFormat: Text.PlainText; wrapMode: Text.Wrap; Layout.fillWidth: true }
            Label { text: qsTr("Use Choose Monitor in the PC menu to change its saved monitor. Disabling this quality profile preserves that choice."); wrapMode: Text.Wrap; Layout.fillWidth: true }
            Label { text: profileDialog.problem; visible: text.length > 0; wrapMode: Text.Wrap; Layout.fillWidth: true; color: "#FBBF24"; Accessible.role: Accessible.AlertMessage }
        }
    }
    footer: DialogButtonBox {
        Button { text: qsTr("Save"); DialogButtonBox.buttonRole: DialogButtonBox.ActionRole; onClicked: profileDialog.saveProfile() }
        Button { text: qsTr("Cancel"); DialogButtonBox.buttonRole: DialogButtonBox.RejectRole }
        onRejected: profileDialog.reject()
    }
}
