import QtQuick 2.9
import QtQuick.Controls 2.5
import QtQuick.Layouts 1.3

NavigableDialog {
    id: bottleneckDialog
    property var profileModel
    property string hostId: ""
    property string hostName: ""
    property bool running: false
    property string progress: ""
    property var speeds: null
    property string saveMessage: ""
    property bool saveFailed: false
    property int headroomPercent: 25
    readonly property real effectiveCapacity: !speeds || speeds.udpFailed ? 0 :
        (speeds.udpConfirmedMbps > 0 ? Math.min(speeds.capacityMbps, speeds.udpConfirmedMbps) : speeds.capacityMbps)
    readonly property int recommendation: effectiveCapacity > 0 ? profileModel.provisionalBitrateMbps(effectiveCapacity, headroomPercent) : 0
    readonly property real hostWindowWidth: Overlay.overlay ? Overlay.overlay.width : (parent ? parent.width : 480)
    readonly property real hostWindowHeight: Overlay.overlay ? Overlay.overlay.height : (parent ? parent.height : 600)
    readonly property real maxValue: speeds ? Math.max(speeds.homeToWork, speeds.homeUp, speeds.workDown, speeds.workToHome, 1) : 1
    title: qsTr("Find the bottleneck")
    width: Math.min(480, Math.max(1, bottleneckDialog.hostWindowWidth - 32))
    closePolicy: Popup.CloseOnEscape

    function start(index, name, includeUdp) {
        var uuid = profileModel.uuidAt(index)
        if (!uuid) return
        hostId = uuid
        hostName = name
        speeds = null
        headroomPercent = 25
        saveMessage = ""
        saveFailed = false
        progress = qsTr("Starting…")
        running = true
        open()
        closeButton.forceActiveFocus()
        profileModel.findBottleneckForComputer(index, !!includeUdp)
    }

    function bottleneckProgress(step) {
        if (running) progress = step
    }

    function bottleneckCompleted(res) {
        if (res.uuid !== hostId || !running) return
        running = false
        speeds = res
    }

    function speedText(value) {
        return value < 0 ? qsTr("Not measured") : qsTr("%1 Mbps").arg(value.toFixed(1))
    }

    function useForThisPc() {
        // The list may have changed during the test: resolve the PC from its uuid now.
        var index = profileModel.indexOfUuid(hostId)
        if (index < 0) {
            saveFailed = true
            saveMessage = qsTr("This PC is no longer in the list.")
            return
        }
        var values = profileModel.profileForComputer(index)
        // A profile can't hold more than its maximum, so a faster path is capped rather than refused.
        var wantedKbps = recommendation * 1000
        if (wantedKbps <= 0) return
        var maxKbps = speeds.maxBitrateKbps
        var capped = wantedKbps > maxKbps
        values.bitrateKbps = capped ? maxKbps : wantedKbps
        var error = profileModel.saveProfileForComputer(hostId, values, true)
        saveFailed = error.length > 0
        saveMessage = saveFailed ? error
                    : capped ? qsTr("Saved for this PC (capped at %1 Mbps).").arg(Math.round(maxKbps / 1000))
                    : qsTr("Saved for this PC.")
    }

    onClosed: {
        if (running) {
            running = false
            profileModel.cancelBottleneck()
        }
    }

    height: Math.min(implicitHeight, Math.max(1, hostWindowHeight - 32))
    contentItem: ScrollView {
      id: resultScroll
      clip: true
      contentWidth: availableWidth
      ColumnLayout {
        width: resultScroll.availableWidth
        spacing: 10

        Label { text: bottleneckDialog.hostName; textFormat: Text.PlainText; font.bold: true; wrapMode: Text.Wrap; Layout.fillWidth: true }

        Label {
            visible: bottleneckDialog.running
            text: bottleneckDialog.progress
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
        BusyIndicator { visible: bottleneckDialog.running; running: visible; Layout.alignment: Qt.AlignHCenter }

        Repeater {
            model: bottleneckDialog.speeds ? [
                { label: qsTr("Home → work (stream)"), value: bottleneckDialog.speeds.homeToWork },
                { label: qsTr("Home internet upload"), value: bottleneckDialog.speeds.homeUp },
                { label: qsTr("Work internet download"), value: bottleneckDialog.speeds.workDown },
                { label: qsTr("Work → home"), value: bottleneckDialog.speeds.workToHome }
            ] : []
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                RowLayout {
                    Layout.fillWidth: true
                    Label { text: modelData.label; Layout.fillWidth: true; wrapMode: Text.Wrap }
                    Label { text: bottleneckDialog.speedText(modelData.value); font.bold: true }
                }
                Rectangle {
                    Layout.fillWidth: true
                    height: 8
                    radius: 4
                    color: "#33808080"
                    Rectangle {
                        height: parent.height
                        radius: 4
                        color: "#60A5FA"
                        width: modelData.value < 0 ? 0 : parent.width * modelData.value / bottleneckDialog.maxValue
                    }
                }
            }
        }

        Label {
            visible: bottleneckDialog.speeds !== null
            text: bottleneckDialog.speeds ? qsTr("Details: home internet download %1, work internet upload %2")
                .arg(bottleneckDialog.speedText(bottleneckDialog.speeds.homeDown))
                .arg(bottleneckDialog.speedText(bottleneckDialog.speeds.workUp)) : ""
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
        Label {
            visible: bottleneckDialog.speeds !== null && bottleneckDialog.speeds.hostNote.length > 0
            text: bottleneckDialog.speeds ? bottleneckDialog.speeds.hostNote : ""
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: "#FBBF24"
            Layout.fillWidth: true
        }
        Label {
            visible: bottleneckDialog.speeds !== null
            text: bottleneckDialog.speeds ? bottleneckDialog.speeds.verdict : ""
            textFormat: Text.PlainText
            font.bold: true
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
        Label {
            visible: bottleneckDialog.speeds !== null && bottleneckDialog.recommendation > 0
            text: bottleneckDialog.speeds ? (bottleneckDialog.speeds.udpConfirmedMbps > 0 ? qsTr("Provisional bitrate capped by UDP probe: %1 Mbps") : qsTr("Provisional TCP-based bitrate: %1 Mbps")).arg(bottleneckDialog.recommendation) : ""
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
        Label {
            objectName: "udpOutcome"
            text: bottleneckDialog.speeds ? bottleneckDialog.speeds.udpStatus : ""
            visible: text.length > 0
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
        Repeater {
            model: bottleneckDialog.speeds ? bottleneckDialog.speeds.udpSamples : []
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: qsTr("%1 Mbps • %2% loss • %3").arg(modelData.wireMbps)
                      .arg(modelData.lossPercent.toFixed(2)).arg(modelData.passed ? qsTr("Passed") : qsTr("Failed"))
            }
        }
        RowLayout {
            visible: bottleneckDialog.effectiveCapacity > 0
            Label { text: qsTr("Safety headroom (%)") }
            SpinBox {
                from: 10
                to: 50
                stepSize: 5
                value: bottleneckDialog.headroomPercent
                onValueModified: {
                    bottleneckDialog.headroomPercent = value
                    bottleneckDialog.saveMessage = ""
                }
            }
        }
        Button {
            objectName: "applyEstimate"
            visible: bottleneckDialog.recommendation > 0
            text: qsTr("Use provisional estimate for this PC")
            onClicked: bottleneckDialog.useForThisPc()
        }
        Label {
            visible: bottleneckDialog.saveMessage.length > 0
            text: bottleneckDialog.saveMessage
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: bottleneckDialog.saveFailed ? "#FBBF24" : palette.text
            Layout.fillWidth: true
            Accessible.role: Accessible.AlertMessage
        }
        Label {
            text: qsTr("Estimate uses the selected safety headroom. Optional UDP measures forward packet loss and arrival variation only; actual stream quality, loaded RTT and sustainable video bitrate are not established. Internet speeds measured by speed.cloudflare.com.")
            wrapMode: Text.Wrap
            opacity: 0.7
            font.pointSize: 9
            Layout.fillWidth: true
        }
    }

    }
    footer: DialogButtonBox {
        Button {
            id: closeButton
            text: bottleneckDialog.running ? qsTr("Cancel") : qsTr("Close")
            DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
        }
        onRejected: bottleneckDialog.reject()
    }
}
