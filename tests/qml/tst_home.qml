import QtQuick 2.9
import QtQuick.Controls 2.2
import QtTest 1.2
import StreamingPreferences 1.0
import Session 1.0
import "../../app/gui"

Item {
    id: window
    width: 1100
    height: 800
    Item { id: toolBar }
    QtObject {
        id: streamSegueErrorDialog
        property string text: ""
        property bool quitAfter: false
        function open() {}
    }
    StackView { id: stackView; anchors.fill: parent; focus: true }
    Component { id: pcPage; PcView {} }

    TestCase {
        name: "DesktopHome"
        when: windowShown
        property var pc
        property var home

        function show(recent) {
            StreamingPreferences.recentApps = recent
            stackView.push(pcPage, {}, StackView.Immediate)
            pc = stackView.currentItem
            pc.computerModel.supportsPreflight = false
            home = findChild(pc, "homePanel")
            verify(home !== null)
            wait(20)
        }
        function init() {
            SessionTestState.initializations = 0
        }
        function cleanup() {
            stackView.clear(StackView.Immediate)
            StreamingPreferences.recentApps = ({})
            wait(20)
        }
        function test_noHistoryShowsOnlyComputers() {
            show({})
            compare(home.hasGame, false)
            compare(findChild(pc, "homePlayButton").visible, false)
        }
        function test_lastGameIsTheHeroAndTheRestAreRecent() {
            show({ "test-host": [2, 3, 1] })
            compare(home.hasGame, true)
            compare(home.heroName, "Racing")
            compare(home.recentIds, [3, 1])
            compare(findChild(pc, "homePlayButton").text, "Play")
        }
        function test_removedGamesAreSkipped() {
            show({ "test-host": [99, 3] })
            compare(home.heroName, "Space")
            compare(home.recentIds, [])
        }
        function test_runningGameComesFirst() {
            show({ "test-host": [2, 3] })
            home.appModel.runningId = 3
            home.refresh()
            compare(home.heroName, "Space")
            compare(home.recentIds, [2])
            compare(findChild(pc, "homePlayButton").text, "Resume")
        }
        function test_playOpensTheStream() {
            show({ "test-host": [2, 3] })
            findChild(pc, "homePlayButton").clicked()
            tryCompare(stackView, "depth", 3)
            compare(stackView.currentItem.appName, "Racing")
        }
        function test_playStillAsksForTwoFactor() {
            show({ "test-host": [2] })
            pc.computerModel.supportsPreflight = true
            findChild(pc, "homePlayButton").clicked()
            compare(stackView.depth, 1)
            compare(pc.computerModel.checkCount, 1)
            pc.computerModel.deliver(200, "")
            tryCompare(stackView, "depth", 3)
            compare(stackView.currentItem.appName, "Racing")
        }
        function test_sleepingComputerIsWokenThenPlayed() {
            show({ "test-host": [2] })
            pc.computerModel.setProperty(0, "online", false)
            pc.computerModel.setProperty(0, "wakeable", true)
            tryCompare(findChild(pc, "homePlayButton"), "text", "Wake and play")
            findChild(pc, "homePlayButton").clicked()
            compare(pc.computerModel.wakeCount, 1)
            tryCompare(findChild(pc, "wakeDialog"), "visible", true)
            compare(stackView.depth, 1)
            pc.computerModel.setProperty(0, "online", true)
            tryCompare(stackView, "depth", 3)
            compare(stackView.currentItem.appName, "Racing")
        }
        function test_cancelledWakeNeverPlays() {
            show({ "test-host": [2] })
            pc.computerModel.setProperty(0, "online", false)
            pc.computerModel.setProperty(0, "wakeable", true)
            findChild(pc, "homePlayButton").clicked()
            var dialog = findChild(pc, "wakeDialog")
            tryCompare(dialog, "visible", true)
            dialog.reject()
            pc.computerModel.setProperty(0, "online", true)
            wait(1300)
            compare(stackView.depth, 1)
        }
        function test_offlineWithoutWakeSaysSo() {
            show({ "test-host": [2] })
            pc.computerModel.setProperty(0, "online", false)
            tryCompare(findChild(pc, "homePlayButton"), "enabled", false)
            compare(home.statusText, "Offline. Turn it on to play.")
        }
        function test_unreachableComputerStopsTryingAtOnce() {
            show({ "test-host": [2] })
            pc.computerModel.setProperty(0, "online", false)
            findChild(pc, "homeGamesButton").clicked()
            tryCompare(findChild(pc, "wakeDialog"), "visible", false)
            compare(pc.computerModel.wakeCount, 0)
            pc.computerModel.setProperty(0, "online", true)
            wait(1300)
            compare(stackView.depth, 1)
        }
        function test_deletingTheComputerDropsItsGames() {
            show({ "test-host": [2] })
            verify(home.appModel !== null)
            pc.removeComputer(0)
            compare(home.appModel, null)
            compare(pc.computerModel.deleteCount, 1)
        }
        function test_onlyOneThingLooksFocused() {
            show({ "test-host": [2, 3] })
            pc.currentIndex = 0
            home.focusTop()
            compare(pc.currentItem.highlighted, false)
            pc.focusComputers()
            compare(pc.currentItem.highlighted, true)
        }
        function test_pageStaysAtTheTopWhenGamesAppear() {
            window.height = 500
            show({})
            StreamingPreferences.recentApps = { "test-host": [2, 3] }
            StreamingPreferences.recentUiAppsChanged("test-host")
            tryCompare(home, "hasGame", true)
            tryVerify(function() { return home.mapToItem(pc, 0, 0).y === 0 }, 1000)
            window.height = 800
        }
        function test_focusedComputerIsFullyVisible() {
            show({ "test-host": [2, 3] })
            pc.currentIndex = 0
            window.height = 500
            pc.focusHomeOrToolbar()
            pc.focusComputers()
            tryVerify(function() { return pc.currentItem.mapToItem(pc, 0, pc.currentItem.height).y <= pc.height }, 1000)
            window.height = 800
        }
        function test_goingUpShowsTheWholeHomePanel() {
            show({ "test-host": [2, 3] })
            pc.contentY += 200
            pc.focusHomeOrToolbar()
            compare(home.mapToItem(pc, 0, 0).y, 0)
        }
        function test_greetingFollowsTheClock_data() {
            return [{ hour: 4, text: "Good evening" }, { hour: 5, text: "Good morning" }, { hour: 12, text: "Good afternoon" }, { hour: 18, text: "Good evening" }]
        }
        function test_greetingFollowsTheClock(data) {
            show({ "test-host": [2] })
            compare(home.greeting(data.hour), data.text)
        }
        function test_arrowKeysMoveBetweenHomeAndComputers() {
            show({ "test-host": [2, 3, 1] })
            var play = findChild(pc, "homePlayButton")
            play.forceActiveFocus()
            keyClick(Qt.Key_Right)
            verify(findChild(pc, "homeGamesButton").activeFocus)
            keyClick(Qt.Key_Left)
            verify(play.activeFocus)
            keyClick(Qt.Key_Down)
            verify(findChild(pc, "homeRecentList").activeFocus)
            keyClick(Qt.Key_Down)
            compare(pc.currentIndex, 0)
            verify(pc.currentItem.activeFocus)
            keyClick(Qt.Key_Up)
            verify(findChild(pc, "homeRecentList").activeFocus)
            keyClick(Qt.Key_Return)
            tryCompare(stackView, "depth", 3)
            compare(stackView.currentItem.appName, "Space")
        }
    }
}
