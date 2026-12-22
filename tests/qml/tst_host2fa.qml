import QtQuick 2.9
import QtQuick.Controls 2.2
import QtTest 1.2
import StreamingPreferences 1.0
import "../../app/gui"

Item {
    id: window
    width: 900
    height: 650
    StackView { id: stackView; anchors.fill: parent }
    Component { id: pcPage; PcView {} }

    TestCase {
        name: "HostSelectionTwoFactor"
        when: windowShown
        function init() {
            stackView.push(pcPage, {}, StackView.Immediate)
            tryCompare(stackView, "depth", 1)
        }
        function cleanup() {
            stackView.clear(StackView.Immediate)
            wait(20)
        }
        function test_configuredOfflineHostDoesNotRequireLivePairing() {
            var pc = stackView.currentItem
            pc.computerModel.setProperty(0, "online", false)
            pc.computerModel.setProperty(0, "paired", false)
            pc.computerModel.setProperty(0, "recoveryEligible", true)
            var button = findChild(pc, "startVibebeamButton")
            verify(button !== null && button.visible)
            pc.computerModel.setProperty(0, "recoveryEligible", false)
            compare(button.visible, false)
        }
        function test_offlineRecoveryRequiresExplicitConfirmation() {
            var pc = stackView.currentItem
            pc.computerModel.setProperty(0, "online", false)
            var button = null
            tryVerify(function() {
                button = findChild(pc, "startVibebeamButton")
                return button !== null && button.visible
            })
            button.clicked()
            var dialog = findChild(pc, "hostRecoveryDialog")
            tryCompare(dialog, "visible", true)
            compare(pc.computerModel.recoveryCount, 0)
            var field = findChild(pc, "recoveryAliasField")
            var confirm = findChild(pc, "confirmHostRecoveryButton")
            verify(!confirm.enabled)
            field.text = "home-recovery"
            verify(confirm.enabled)
            var check = findChild(pc, "checkHostRecoveryButton")
            check.clicked()
            compare(pc.computerModel.recoveryCount, 0)
            compare(pc.computerModel.recoveryCheckCount, 1)
            verify(!confirm.enabled)
            pc.computerModel.deliverRecovery("Status checked")
            verify(confirm.enabled)
            confirm.clicked()
            compare(pc.computerModel.recoveryCount, 1)
            compare(pc.computerModel.lastRecoveryAlias, "home-recovery")
            verify(!confirm.enabled)
            pc.computerModel.deliverRecovery("Recovery completed")
            compare(dialog.running, false)
            compare(dialog.recoveryMessage, "Recovery completed")
            dialog.close()
        }
        function test_codeNeededBeforeOpeningAppList() {
            var pc = stackView.currentItem
            pc.selectHost(0, "Home", false)
            compare(stackView.depth, 1)
            compare(pc.computerModel.checkCount, 1)
            compare(pc.computerModel.lastCode, "")
            pc.computerModel.deliver(470, "")
            compare(stackView.depth, 1)
            verify(pc.hostAuthPending)
            var dialog = findChild(pc, "hostTwoFactorDialog")
            tryCompare(dialog, "visible", true)
            dialog.reject()
            compare(pc.hostAuthPending, false)
            compare(stackView.depth, 1)
            compare(pc.computerModel.cancelCount, 1)
        }
        function test_successOpensAppGridWithoutSecondChallenge() {
            var pc = stackView.currentItem
            pc.selectHost(0, "Home", false)
            compare(stackView.depth, 1)
            pc.computerModel.deliver(200, "")
            tryCompare(stackView, "depth", 2)
            compare(stackView.currentItem.objectName, "Home")
            compare(pc.computerModel.checkCount, 1)
        }
        function test_wrongCodeStaysOnComputersAndCanRetry() {
            var pc = stackView.currentItem
            pc.selectHost(0, "Home", false)
            pc.computerModel.deliver(470, "")
            var dialog = findChild(pc, "hostTwoFactorDialog")
            tryCompare(dialog, "visible", true)
            var field = findChild(pc, "hostTwoFactorCode")
            field.text = "123456"
            dialog.accept()
            compare(pc.computerModel.lastCode, "123456")
            compare(stackView.depth, 1)
            pc.computerModel.deliver(471, "")
            tryCompare(dialog, "visible", true)
            compare(stackView.depth, 1)
            dialog.reject()
        }
        function test_lockoutAndCancellationNeverNavigate() {
            var pc = stackView.currentItem
            pc.selectHost(0, "Home", false)
            pc.computerModel.deliver(472, "")
            compare(stackView.depth, 1)
            verify(!pc.hostAuthPending)
        }
        function test_profileEditorGetsGlobalBitrateTarget() {
            var pc = stackView.currentItem
            var editor = findChild(pc, "hostProfileDialog")
            verify(editor !== null)
            compare(editor.globalBitrateKbps, StreamingPreferences.bitrateKbps)
            StreamingPreferences.bitrateKbps = 12345
            compare(editor.globalBitrateKbps, 12345)
            StreamingPreferences.bitrateKbps = 20000
        }
        function test_profileEditorUsesFastestDisplay() {
            var editor = findChild(stackView.currentItem, "hostProfileDialog")
            verify(editor.presetSource === StreamingPreferences)
            editor.edit({ uuid: "test-host", name: "Home", enabled: false, width: 1920, height: 1080, fps: 60,
                          bitrateKbps: 20000, adaptiveBitrate: true })
            tryCompare(editor, "visible", true)
            compare(editor.refreshHz, 120)
            editor.close()
            tryCompare(editor, "visible", false)
        }
        function test_legacyHostKeepsOldLaunchFlow() {
            var pc = stackView.currentItem
            pc.computerModel.supportsPreflight = false
            pc.selectHost(0, "Home", false)
            tryCompare(stackView, "depth", 2)
            compare(pc.computerModel.checkCount, 0)
        }
    }
}
