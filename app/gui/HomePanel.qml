import QtQuick 2.9
import QtQuick.Controls 2.2
import QtQuick.Layouts 1.3

import AppModel 1.0
import ComputerManager 1.0
import StreamingPreferences 1.0
import "ConsoleStyle.js" as Style

// Top of the PC page: the last game played, then the other recent games on that PC.
// Everything comes from history this device already keeps.
Item {
    id: home
    objectName: "homePanel"

    property var computerModel: null
    property int hostCount: 0
    property string hostUuid: ""
    property string hostName: ""
    property var appModel: null
    property int heroId: 0
    property string heroName: ""
    property url heroArt: ""
    property bool heroRunning: false
    property bool canPlay: false
    property bool willWake: false
    property string statusText: ""
    property var recentIds: []
    property int revision: 0
    readonly property bool hasGame: heroId > 0

    signal playRequested(string uuid, int appId, string appName)
    signal gamesRequested(string uuid)
    signal moveUp()
    signal moveDown()

    implicitHeight: hasGame ? content.implicitHeight : 0
    visible: hasGame

    function greeting(hour) {
        return hour >= 5 && hour < 12 ? qsTr("Good morning") : hour >= 12 && hour < 18 ? qsTr("Good afternoon") : qsTr("Good evening")
    }
    function focusTop() { playButton.enabled ? playButton.forceActiveFocus(Qt.TabFocus) : gamesButton.forceActiveFocus(Qt.TabFocus) }
    function focusBottom() { recentIds.length > 0 ? recentList.forceActiveFocus(Qt.TabFocus) : focusTop() }

    // Prefer the PC played last, then any PC that is on, then any with history.
    function chooseHost() {
        var best = -1, bestScore = 0
        for (var i = 0; i < hostCount; i++) {
            var uuid = computerModel.uuidAt(i)
            if (StreamingPreferences.recentUiApps(uuid).length === 0) continue
            var score = uuid === StreamingPreferences.uiLastHostUuid ? 3 : computerModel.get(i).online ? 2 : 1
            if (score > bestScore) { best = i; bestScore = score }
        }
        return best
    }

    // Must run before the PC behind the model is deleted.
    function release() {
        var old = appModel
        hostUuid = ""
        heroId = 0
        recentIds = []
        appModel = null
        if (old) old.destroy()
    }

    function refresh() {
        if (!computerModel) return
        var index = chooseHost()
        if (index < 0) { release(); return }
        var uuid = computerModel.uuidAt(index)
        if (uuid !== hostUuid) {
            release()
            appModel = Qt.createQmlObject('import AppModel 1.0; AppModel {}', home, '')
            appModel.initialize(ComputerManager, index, false)
            hostUuid = uuid
        }

        var history = StreamingPreferences.recentUiApps(uuid)
        var running = appModel.getRunningAppId()
        var ids = []
        for (var i = 0; i < history.length; i++)
            if (appModel.indexOfApp(history[i]) >= 0) ids.push(history[i])
        if (running > 0 && appModel.indexOfApp(running) >= 0)
            ids = [running].concat(ids.filter(function(id) { return id !== running }))

        var host = computerModel.get(index)
        hostName = host.name
        heroRunning = host.online && running > 0 && ids[0] === running
        willWake = !host.online && !host.statusUnknown && host.wakeable
        canPlay = host.online || host.statusUnknown || host.wakeable
        statusText = host.statusUnknown ? qsTr("Checking…") :
                     heroRunning ? qsTr("Running now") :
                     host.online ? (host.paired ? qsTr("Ready · %1").arg(host.profileSummary) : qsTr("Pair this PC again to play.")) :
                     host.wakeable ? qsTr("Asleep or off. Vibelight can wake it.") :
                                     qsTr("Offline. Turn it on to play.")
        var hero = ids.length > 0 ? appModel.get(appModel.indexOfApp(ids[0])) : null
        heroName = hero ? hero.name : ""
        heroArt = hero && !Style.placeholder(hero.boxart) ? hero.boxart : ""
        heroId = hero ? hero.appid : 0
        var rest = ids.slice(1, 13)
        // Replacing the list resets its position, so only do it when the games changed.
        if (JSON.stringify(rest) !== JSON.stringify(recentIds)) recentIds = rest
        revision++
    }

    Component.onCompleted: refresh()

    // The PC and app models hear about a change one after the other; wait for both.
    Connections {
        target: home.computerModel
        function onDataChanged() { Qt.callLater(home.refresh) }
        function onRowsInserted() { Qt.callLater(home.refresh) }
        function onRowsRemoved() { Qt.callLater(home.refresh) }
        function onModelReset() { Qt.callLater(home.refresh) }
    }
    Connections {
        target: home.appModel
        function onDataChanged() { Qt.callLater(home.refresh) }
        function onRowsInserted() { Qt.callLater(home.refresh) }
        function onRowsRemoved() { Qt.callLater(home.refresh) }
    }
    Connections {
        target: StreamingPreferences
        function onRecentUiAppsChanged() { Qt.callLater(home.refresh) }
    }

    // A tiny decode stretched wide gives a soft backdrop without a GPU blur.
    Image {
        anchors.fill: parent
        source: home.heroArt
        sourceSize.width: 24
        fillMode: Image.PreserveAspectCrop
        smooth: true
        asynchronous: true
        opacity: 0.35
    }
    Rectangle {
        anchors.fill: parent
        gradient: Gradient {
            GradientStop { position: 0; color: "#40060918" }
            GradientStop { position: 1; color: "#060918" }
        }
    }

    Column {
        id: content
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: 24
        anchors.rightMargin: 24
        topPadding: 24
        spacing: 20

        Row {
            width: parent.width
            spacing: 28

            Rectangle {
                id: heroCover
                width: 180
                height: 240
                radius: 12
                color: "#131B30"
                border.color: "#2A3558"
                Image {
                    anchors.fill: parent
                    anchors.margins: 1
                    source: home.heroArt
                    sourceSize.width: 360
                    sourceSize.height: 480
                    fillMode: Image.PreserveAspectCrop
                    asynchronous: true
                }
                Label {
                    anchors.centerIn: parent
                    visible: home.heroArt.toString() === ""
                    text: home.heroName.charAt(0).toUpperCase()
                    font.pixelSize: 72
                    font.weight: Font.DemiBold
                    color: "#818CF8"
                }
            }

            Column {
                width: parent.width - heroCover.width - parent.spacing
                anchors.verticalCenter: parent.verticalCenter
                spacing: 10

                Label {
                    width: parent.width
                    text: (home.revision >= 0 ? home.greeting(new Date().getHours()) : "") + "  ·  " +
                          (home.heroRunning ? qsTr("Running on %1") : qsTr("Continue on %1")).arg(home.hostName)
                    font.pixelSize: 16
                    font.weight: Font.DemiBold
                    color: home.heroRunning ? "#86EFAC" : "#A5B4FC"
                    elide: Text.ElideRight
                }
                Label {
                    width: parent.width
                    text: home.heroName
                    font.pixelSize: 40
                    font.weight: Font.Bold
                    color: "#F8FAFC"
                    wrapMode: Text.Wrap
                    maximumLineCount: 2
                    elide: Text.ElideRight
                }
                Label {
                    width: parent.width
                    text: home.statusText
                    font.pixelSize: 16
                    color: "#CBD5E1"
                    elide: Text.ElideRight
                }
                Row {
                    topPadding: 6
                    spacing: 12
                    HomeButton {
                        id: playButton
                        objectName: "homePlayButton"
                        primary: true
                        enabled: home.canPlay
                        text: home.heroRunning ? qsTr("Resume") : home.willWake ? qsTr("Wake and play") : qsTr("Play")
                        onClicked: home.playRequested(home.hostUuid, home.heroId, home.heroName)
                        Keys.onRightPressed: gamesButton.forceActiveFocus(Qt.TabFocus)
                        Keys.onLeftPressed: {}
                        Keys.onUpPressed: home.moveUp()
                        Keys.onDownPressed: home.recentIds.length > 0 ? recentList.forceActiveFocus(Qt.TabFocus) : home.moveDown()
                    }
                    HomeButton {
                        id: gamesButton
                        objectName: "homeGamesButton"
                        text: qsTr("All games")
                        enabled: home.canPlay || !playButton.enabled
                        onClicked: home.gamesRequested(home.hostUuid)
                        Keys.onLeftPressed: if (playButton.enabled) playButton.forceActiveFocus(Qt.TabFocus)
                        Keys.onRightPressed: {}
                        Keys.onUpPressed: home.moveUp()
                        Keys.onDownPressed: home.recentIds.length > 0 ? recentList.forceActiveFocus(Qt.TabFocus) : home.moveDown()
                    }
                }
            }
        }

        Label {
            visible: home.recentIds.length > 0
            text: qsTr("Recent games")
            font.pixelSize: 20
            font.weight: Font.DemiBold
            color: "#E2E8F0"
        }

        ListView {
            id: recentList
            objectName: "homeRecentList"
            visible: home.recentIds.length > 0
            width: parent.width
            height: 214
            orientation: ListView.Horizontal
            spacing: 14
            clip: true
            activeFocusOnTab: visible
            boundsBehavior: Flickable.StopAtBounds
            model: home.recentIds
            highlightMoveDuration: StreamingPreferences.uiReducedMotion ? 0 : 150

            function play(row) {
                var id = home.recentIds[row]
                if (home.canPlay && id) home.playRequested(home.hostUuid, id, home.appModel.get(home.appModel.indexOfApp(id)).name)
            }
            Keys.onLeftPressed: decrementCurrentIndex()
            Keys.onRightPressed: incrementCurrentIndex()
            Keys.onUpPressed: home.focusTop()
            Keys.onDownPressed: home.moveDown()
            Keys.onReturnPressed: play(currentIndex)
            Keys.onEnterPressed: play(currentIndex)

            delegate: Item {
                id: tile
                readonly property bool current: recentList.activeFocus && ListView.isCurrentItem
                readonly property var game: home.revision >= 0 && home.appModel && home.appModel.indexOfApp(modelData) >= 0
                                            ? home.appModel.get(home.appModel.indexOfApp(modelData)) : ({})
                readonly property bool hasArt: !Style.placeholder(game.boxart)
                width: 134
                height: recentList.height
                Accessible.role: Accessible.Button
                Accessible.name: game.name || ""

                Rectangle {
                    id: cover
                    x: 2; y: 2
                    width: 130
                    height: 174
                    radius: 10
                    color: "#131B30"
                    Image {
                        anchors.fill: parent
                        source: tile.hasArt ? tile.game.boxart : ""
                        sourceSize.width: 260
                        sourceSize.height: 348
                        fillMode: Image.PreserveAspectCrop
                        asynchronous: true
                    }
                    Label {
                        anchors.centerIn: parent
                        visible: !tile.hasArt
                        text: (tile.game.name || "").charAt(0).toUpperCase()
                        font.pixelSize: 48
                        font.weight: Font.DemiBold
                        color: "#818CF8"
                    }
                    Rectangle {
                        anchors.fill: parent
                        anchors.margins: -2
                        radius: 12
                        color: "transparent"
                        border.width: tile.current ? 3 : tileMouse.containsMouse ? 2 : 0
                        border.color: tile.current ? "#F8FAFC" : "#818CF8"
                    }
                }
                Label {
                    anchors.top: cover.bottom
                    anchors.topMargin: 8
                    width: cover.width
                    text: tile.game.name || ""
                    font.pixelSize: 14
                    color: tile.current ? "#F8FAFC" : "#CBD5E1"
                    elide: Text.ElideRight
                }
                MouseArea {
                    id: tileMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    onClicked: recentList.play(index)
                }
            }
        }
    }
}
