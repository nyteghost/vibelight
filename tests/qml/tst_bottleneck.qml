import QtQuick 2.9
import QtTest 1.2
import "../../app/gui"

Item {
    id: stackView
    width: 480
    height: 610
    BottleneckDialog {
        id: dialog
        profileModel: QtObject {
            function provisionalBitrateMbps(rate, margin) { return Math.floor(rate * (100 - margin) / 100) }
        }
    }
    TestCase {
        name: "BottleneckResult"
        when: windowShown
        function test_udpFailureAndRecovery() {
            var result = { homeToWork: 100, workToHome: 100, homeUp: 100, workDown: 100, homeDown: 100,
                workUp: 100, capacityMbps: 100, suggestedMbps: 75, udpConfirmedMbps: 0,
                udpStatus: "Sweep failed", udpFailed: true, udpSamples: [], hostNote: "", verdict: "TCP OK" }
            dialog.speeds = result
            dialog.open()
            tryCompare(dialog, "opened", true)
            var apply = findChild(dialog.contentItem, "applyEstimate")
            verify(apply !== null)
            compare(apply.visible, false)
            compare(findChild(dialog.contentItem, "udpOutcome").text, "Sweep failed")
            dialog.speeds = Object.assign({}, result, { udpFailed: false, udpConfirmedMbps: 80, udpStatus: "Confirmed" })
            compare(apply.visible, true)
            compare(dialog.recommendation, 60)
            dialog.headroomPercent = 50
            compare(dialog.recommendation, 40)
            verify(dialog.height <= stackView.height)
            dialog.close()
        }
    }
}
