import QtQuick 2.9

ListModel {
    signal pairingCompleted(var error)
    signal connectionTestCompleted(int result, string blockedPorts)
    signal monitorsReady(int computerIndex, var ids, var names, string current, string error)
    signal twoFactorCheckCompleted(int computerIndex, int status, string error)
    signal bottleneckProgress(string message)
    signal bottleneckCompleted(var result)
    signal recoveryCompleted(string uuid, string message)
    property int recoveryCount: 0
    property int recoveryCheckCount: 0
    property string lastRecoveryAlias: ""
    property bool supportsPreflight: true
    property int checkCount: 0
    property int cancelCount: 0
    property string lastCode: ""
    ListElement {
        name: "Home"
        online: true
        paired: true
        recoveryEligible: true
        serverSupported: true
        statusUnknown: false
        wakeable: false
        busy: false
        profileSummary: "Global defaults"
        details: "Test host"
    }
    function initialize(manager) {}
    function supportsHostTwoFactorPreflight(index) { return supportsPreflight && index === 0 }
    function checkTwoFactorForComputer(index, code) { checkCount++; lastCode = code }
    function cancelTwoFactorForComputer(index) { cancelCount++ }
    function deliver(status, error) { twoFactorCheckCompleted(0, status, error || "") }
    function profileForComputer(index) { return { uuid: "test-host", name: "Home", monitor: "", enabled: false,
        width: 1920, height: 1080, fps: 60, bitrateKbps: 20000, adaptiveBitrate: true } }
    function chooseMonitorForComputer(index) {}
    function findBottleneckForComputer(index, includeUdp) {}
    function provisionalBitrateMbps(capacity, headroom) { return Math.floor(capacity * (100 - headroom) / 500) * 5 }
    function cancelBottleneck() {}
    function uuidAt(index) { return index === 0 ? "test-host" : "" }
    function indexOfUuid(uuid) { return uuid === "test-host" ? 0 : -1 }
    function generatePinString() { return "1234" }
    property int pairCount: 0
    property int lastPairIndex: -1
    property string lastPairPin: ""
    function pairComputer(index, pin) { pairCount++; lastPairIndex = index; lastPairPin = pin }
    function testConnectionForComputer(index) {}
    property int wakeCount: 0
    property int deleteCount: 0
    function wakeComputer(index) { wakeCount++ }
    function recoveryAlias(uuid) { return lastRecoveryAlias }
    function recoverHost(uuid, alias) { recoveryCount++; lastRecoveryAlias = alias; return "" }
    function checkRecoveryHost(uuid, alias) { recoveryCheckCount++; lastRecoveryAlias = alias; return "" }
    function deliverRecovery(message) { recoveryCompleted("test-host", message) }
    function renameComputer(index, name) {}
    function deleteComputer(index) { deleteCount++ }
}
