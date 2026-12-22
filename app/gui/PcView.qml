import QtQuick 2.9
import QtQuick.Controls 2.2
import QtQuick.Layouts 1.3

import ComputerModel 1.0

import ComputerManager 1.0
import StreamingPreferences 1.0
import SystemProperties 1.0
import SdlGamepadKeyNavigation 1.0

CenteredGridView {
    property ComputerModel computerModel : createModel()

    id: pcGrid
    focus: true
    activeFocusOnTab: true
    topMargin: 20
    bottomMargin: 5
    // Fit one complete card on narrower windows while retaining the familiar
    // 350px tile and keyboard/gamepad GridView navigation on larger screens.
    cellWidth: Math.min(350, Math.max(260, width - 20))
    cellHeight: 344
    objectName: qsTr("Computers")

    property bool hostAuthPending: false
    property int hostAuthIndex: -1
    property string hostAuthName: ""
    property bool hostAuthShowAll: false

    function openHostApps(index, name, showAll) {
        var component = Qt.createComponent("AppView.qml")
        if (component.status !== Component.Ready) {
            errorDialog.text = qsTr("Couldn't open the host's app list: ") + component.errorString()
            errorDialog.helpText = ""
            errorDialog.open()
            return
        }
        var page = component.createObject(stackView, {
            "computerIndex": index, "objectName": name, "showHiddenGames": showAll
        })
        if (!page) {
            errorDialog.text = qsTr("Couldn't create the host's app list.")
            errorDialog.helpText = ""
            errorDialog.open()
            return
        }
        stackView.push(page)
    }

    function cancelHostSelection() {
        if (hostAuthPending && hostAuthIndex >= 0) {
            computerModel.cancelTwoFactorForComputer(hostAuthIndex)
        }
        hostAuthPending = false
        hostAuthIndex = -1
        hostAuthWaitDialog.close()
        hostTwoFactorDialog.close()
    }

    function selectHost(index, name, showAll) {
        if (hostAuthPending) return
        if (!computerModel.supportsHostTwoFactorPreflight(index)) {
            // Legacy hosts retain their existing prompt at actual stream launch.
            openHostApps(index, name, showAll)
            return
        }
        hostAuthPending = true
        hostAuthIndex = index
        hostAuthName = name
        hostAuthShowAll = showAll
        hostAuthWaitDialog.open()
        computerModel.checkTwoFactorForComputer(index, "")
    }

    function twoFactorCheckComplete(index, status, error) {
        if (!hostAuthPending || index !== hostAuthIndex) return
        hostAuthWaitDialog.close()
        if (status === 200) {
            var name = hostAuthName
            var showAll = hostAuthShowAll
            hostAuthPending = false
            hostAuthIndex = -1
            openHostApps(index, name, showAll)
            return
        }
        if (status === 470 || status === 471) {
            hostTwoFactorDialog.message = status === 471 ?
                qsTr("That code was not accepted. Enter a new code or a backup code.") :
                qsTr("This computer requires a two-factor code before opening its apps.")
            hostTwoFactorDialog.open()
            return
        }
        cancelHostSelection()
        errorDialog.text = status === 472 ?
            qsTr("Too many incorrect two-factor codes. Please try again later.") :
            status === 473 ? qsTr("Two-factor verification is unavailable on the host.") :
            (error || qsTr("The host could not verify two-factor access."))
        errorDialog.helpText = ""
        errorDialog.open()
    }

    Component.onCompleted: {
        // Don't show any highlighted item until interacting with them.
        // We do this here instead of onActivated to avoid losing the user's
        // selection when backing out of a different page of the app.
        currentIndex = -1
    }

    // Note: Any initialization done here that is critical for streaming must
    // also be done in CliStartStreamSegue.qml, since this code does not run
    // for command-line initiated streams.
    StackView.onActivated: {
        // Setup signals on CM
        ComputerManager.computerAddCompleted.connect(addComplete)

        // Highlight the first item if a gamepad is connected
        if (currentIndex === -1 && SdlGamepadKeyNavigation.getConnectedGamepads() > 0) {
            currentIndex = 0
        }
    }

    StackView.onDeactivating: {
        ComputerManager.computerAddCompleted.disconnect(addComplete)
        if (hostAuthPending) cancelHostSelection()
    }

    function pairingComplete(error)
    {
        // Close the PIN dialog
        pairDialog.close()

        // Display a failed dialog if we got an error
        if (error !== undefined) {
            errorDialog.text = error
            errorDialog.helpText = ""
            errorDialog.open()
        }
    }

    function addComplete(success, detectedPortBlocking)
    {
        if (!success) {
            errorDialog.text = qsTr("Unable to connect to the specified PC.")

            if (detectedPortBlocking) {
                errorDialog.text += "\n\n" + qsTr("This PC's Internet connection is blocking Vibelight. Streaming over the Internet may not work while connected to this network.")
            }
            else {
                errorDialog.helpText = qsTr("Click the Help button for possible solutions.")
            }

            errorDialog.open()
        }
    }

    function createModel()
    {
        var model = Qt.createQmlObject('import ComputerModel 1.0; ComputerModel {}', parent, '')
        model.initialize(ComputerManager)
        model.pairingCompleted.connect(pairingComplete)
        model.connectionTestCompleted.connect(testConnectionDialog.connectionTestComplete)
        model.monitorsReady.connect(chooseMonitorDialog.monitorsReady)
        model.bottleneckProgress.connect(bottleneckDialog.bottleneckProgress)
        model.bottleneckCompleted.connect(bottleneckDialog.bottleneckCompleted)
        model.recoveryCompleted.connect(hostRecoveryDialog.completed)
        model.twoFactorCheckCompleted.connect(twoFactorCheckComplete)
        return model
    }

    // Home dashboard: the header scrolls with the cards, keeping controller
    // and keyboard GridView navigation unchanged.
    header: Item {
        width: pcGrid.width
        height: pcGrid.count > 0 ? dashboardHeader.implicitHeight + 36 : 0
        visible: pcGrid.count > 0

        Column {
            id: dashboardHeader
            anchors.left: parent.left
            anchors.leftMargin: 24
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.topMargin: 22
            spacing: 8

            Button {
                id: networkTestButton
                objectName: "dashboardNetworkTestButton"
                text: qsTr("Network test")
                activeFocusOnTab: true
                onClicked: {
                    networkTestDialog.queued = SystemProperties.networkTestQueued()
                    networkTestDialog.open()
                }
                Keys.onDownPressed: pcGrid.forceActiveFocus()
            }
            Label {
                text: qsTr("YOUR COMPUTERS · %1").arg(pcGrid.count)
                font.pixelSize: 12
                font.bold: true
                font.letterSpacing: 2
                color: "#818CF8"
            }
            Label {
                text: qsTr("Your streaming workspace")
                font.pixelSize: 24
                font.weight: Font.DemiBold
                color: "#E2E8F0"
                elide: Text.ElideRight
                width: parent.width
            }
            Label {
                text: qsTr("Open a host for apps. Profile saves its quality settings; Display chooses its monitor.")
                font.pixelSize: 13
                color: "#94A3B8"
                wrapMode: Text.WordWrap
                width: parent.width
            }
        }
    }

    Row {
        anchors.centerIn: parent
        spacing: 5
        visible: pcGrid.count === 0

        BusyIndicator {
            id: searchSpinner
            visible: StreamingPreferences.enableMdns
            running: visible
        }

        Label {
            height: searchSpinner.height
            elide: Label.ElideRight
            text: StreamingPreferences.enableMdns ? qsTr("Searching for compatible hosts on your local network...")
                                                  : qsTr("Automatic PC discovery is disabled. Add your PC manually.")
            font.pointSize: 20
            verticalAlignment: Text.AlignVCenter
            wrapMode: Text.Wrap
        }
    }

    model: computerModel

    delegate: NavigableItemDelegate {
        width: pcGrid.cellWidth - 12
        height: pcGrid.cellHeight - 12
        grid: pcGrid

        property alias pcContextMenu : pcContextMenuLoader.item

        Rectangle {
            id: availabilityBadge
            anchors.top: parent.top
            anchors.topMargin: 20
            anchors.right: parent.right
            anchors.rightMargin: 20
            width: availabilityText.implicitWidth + 24
            height: 28
            radius: 14
            color: model.statusUnknown ? "#1E293B" : (model.online ? "#123C35" : "#38232B")
            border.color: model.statusUnknown ? "#475569" : (model.online ? "#166954" : "#6F3642")

            Label {
                id: availabilityText
                anchors.centerIn: parent
                text: model.statusUnknown ? qsTr("Checking") : (model.online ? qsTr("Online") : qsTr("Offline"))
                color: model.statusUnknown ? "#CBD5E1" : (model.online ? "#86EFAC" : "#FDA4AF")
                font.pixelSize: 12
                font.bold: true
            }
        }

        Image {
            id: pcIcon
            anchors.horizontalCenter: parent.horizontalCenter
            y: 65
            source: "qrc:/res/desktop_windows-48px.svg"
            sourceSize {
                width: 110
                height: 110
            }
        }

        Image {
            // TODO: Tooltip
            id: stateIcon
            anchors.horizontalCenter: pcIcon.horizontalCenter
            anchors.verticalCenter: pcIcon.verticalCenter
            anchors.verticalCenterOffset: !model.online ? -18 : -16
            visible: !model.statusUnknown && (!model.online || !model.paired)
            source: !model.online ? "qrc:/res/warning_FILL1_wght300_GRAD200_opsz24.svg" : "qrc:/res/baseline-lock-24px.svg"
            sourceSize {
                width: !model.online ? 75 : 70
                height: !model.online ? 75 : 70
            }
        }

        BusyIndicator {
            id: statusUnknownSpinner
            anchors.horizontalCenter: pcIcon.horizontalCenter
            anchors.verticalCenter: pcIcon.verticalCenter
            anchors.verticalCenterOffset: -15
            width: 75
            height: 75
            visible: model.statusUnknown
            running: visible
        }

        Label {
            id: pcNameText
            text: model.name

            width: parent.width - 40
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: pcIcon.bottom
            anchors.topMargin: 12
            height: 48
            font.pixelSize: 25
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            elide: Text.ElideRight
        }

        Label {
            id: hostStatus
            anchors.top: pcNameText.bottom
            anchors.topMargin: 2
            anchors.horizontalCenter: parent.horizontalCenter
            width: parent.width - 32
            text: model.statusUnknown ? qsTr("Checking host availability…") :
                  !model.online ? (model.wakeable ? qsTr("Offline — Wake PC is available") : qsTr("Host offline — check connection")) :
                  !model.paired ? qsTr("Pair this computer to continue") :
                                  qsTr("Ready · %1").arg(model.profileSummary)
            color: "#94A3B8"
            font.pixelSize: 13
            horizontalAlignment: Text.AlignHCenter
            elide: Text.ElideRight
        }

        Button {
            anchors.left: parent.left
            anchors.leftMargin: 20
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 12
            focusPolicy: Qt.NoFocus
            text: qsTr("Profile…")
            font.pixelSize: 12
            onClicked: hostProfileDialog.edit(computerModel.profileForComputer(index))
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Set streaming quality for this PC (P key)")
        }

        Button {
            anchors.right: parent.right
            anchors.rightMargin: 20
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 12
            visible: model.online && model.paired
            focusPolicy: Qt.NoFocus // Card remains the keyboard/gamepad focus target
            text: qsTr("Display…")
            font.pixelSize: 12
            onClicked: computerModel.chooseMonitorForComputer(index)
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Choose a physical or virtual monitor for this host (D key)")
        }

        Button {
            objectName: "startVibebeamButton"
            anchors.right: parent.right
            anchors.rightMargin: 20
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 12
            visible: !model.online && !model.statusUnknown && model.recoveryEligible
            focusPolicy: Qt.NoFocus
            text: qsTr("Start host…")
            font.pixelSize: 12
            onClicked: hostRecoveryDialog.prepare(index, model.name)
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Recover Vibebeam using a previously configured SSH connection")
        }

        Loader {
            id: pcContextMenuLoader
            asynchronous: true
            sourceComponent: NavigableMenu {
                id: pcContextMenu
                initiator: pcContextMenuLoader.parent
                MenuItem {
                    text: qsTr("PC Status: %1").arg(model.online ? qsTr("Online") : qsTr("Offline"))
                    font.bold: true
                    enabled: false
                }
                NavigableMenuItem {
                    text: qsTr("View All Apps")
                    onTriggered: {
                        pcGrid.selectHost(index, model.name, true)
                    }
                    visible: model.online && model.paired
                }
                NavigableMenuItem {
                    text: qsTr("Wake PC")
                    onTriggered: computerModel.wakeComputer(index)
                    visible: !model.online && model.wakeable
                }
                NavigableMenuItem {
                    text: qsTr("Start / Restart Vibebeam…")
                    visible: model.recoveryEligible && !model.statusUnknown
                    enabled: !model.online || !model.busy
                    onTriggered: hostRecoveryDialog.prepare(index, model.name)
                }
                NavigableMenuItem {
                    text: qsTr("Test Network")
                    onTriggered: {
                        computerModel.testConnectionForComputer(index)
                        testConnectionDialog.open()
                    }
                }
                NavigableMenuItem {
                    text: qsTr("Find the bottleneck")
                    onTriggered: bottleneckDialog.start(index, model.name, false)
                    visible: model.online && model.paired
                }

                NavigableMenuItem {
                    text: qsTr("Find the bottleneck (TCP + UDP)")
                    onTriggered: bottleneckDialog.start(index, model.name, true)
                    visible: model.online && model.paired && !model.busy
                }
                NavigableMenuItem {
                    text: qsTr("Streaming profile…")
                    onTriggered: hostProfileDialog.edit(computerModel.profileForComputer(index))
                }

                NavigableMenuItem {
                    text: qsTr("Choose Monitor...")
                    onTriggered: computerModel.chooseMonitorForComputer(index)
                    visible: model.online && model.paired
                }

                NavigableMenuItem {
                    text: qsTr("Rename PC")
                    onTriggered: {
                        renamePcDialog.pcIndex = index
                        renamePcDialog.originalName = model.name
                        renamePcDialog.open()
                    }
                }
                NavigableMenuItem {
                    text: qsTr("Delete PC")
                    onTriggered: {
                        deletePcDialog.pcIndex = index
                        deletePcDialog.pcName = model.name
                        deletePcDialog.open()
                    }
                }
                NavigableMenuItem {
                    text: qsTr("View Details")
                    onTriggered: {
                        showPcDetailsDialog.pcDetails = model.details
                        showPcDetailsDialog.open()
                    }
                }
            }
        }

        onClicked: {
            if (model.online) {
                if (!model.serverSupported) {
                    errorDialog.text = qsTr("The version of GeForce Experience on %1 is not supported by this build of Vibelight. You must update Vibelight to stream from %1.").arg(model.name)
                    errorDialog.helpText = ""
                    errorDialog.open()
                }
                else if (model.paired) {
                    // Verify host access before entering the app grid.
                    pcGrid.selectHost(index, model.name, false)
                }
                else {
                    var pin = computerModel.generatePinString()

                    // Kick off pairing in the background
                    computerModel.pairComputer(index, pin)

                    // Display the pairing dialog
                    pairDialog.pin = pin
                    pairDialog.open()
                }
            } else if (!model.online) {
                // Using open() here because it may be activated by keyboard
                pcContextMenu.open()
            }
        }

        onPressAndHold: {
            // popup() ensures the menu appears under the mouse cursor
            if (pcContextMenu.popup) {
                pcContextMenu.popup()
            }
            else {
                // Qt 5.9 doesn't have popup()
                pcContextMenu.open()
            }
        }

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.RightButton;
            onClicked: {
                parent.pressAndHold()
            }
        }

        // Keyboard alternative to the Display button; controller users can
        // use the existing context menu to reach the same action.
        Keys.onPressed: {
            if (event.key === Qt.Key_D && model.online && model.paired) {
                computerModel.chooseMonitorForComputer(index)
                event.accepted = true
            } else if (event.key === Qt.Key_P) {
                hostProfileDialog.edit(computerModel.profileForComputer(index))
                event.accepted = true
            }
        }

        Keys.onMenuPressed: {
            // We must use open() here so the menu is positioned on
            // the ItemDelegate and not where the mouse cursor is
            pcContextMenu.open()
        }

        Keys.onDeletePressed: {
            deletePcDialog.pcIndex = index
            deletePcDialog.pcName = model.name
            deletePcDialog.open()
        }
    }

    NavigableDialog {
        id: hostRecoveryDialog
        objectName: "hostRecoveryDialog"
        title: qsTr("Start / Restart Vibebeam")
        property string uuid: ""
        property string hostName: ""
        property bool running: false
        property string recoveryMessage: ""
        closePolicy: running ? Popup.NoAutoClose : Popup.CloseOnEscape

        function prepare(index, name) {
            if (running) return
            uuid = computerModel.uuidAt(index)
            if (!uuid) return
            hostName = name
            recoveryAliasField.text = computerModel.recoveryAlias(uuid)
            recoveryMessage = ""
            open()
        }

        function completed(completedUuid, message) {
            if (completedUuid !== uuid) return
            running = false
            recoveryMessage = message
        }

        contentItem: ColumnLayout {
            implicitWidth: Math.min(420, Math.max(200, pcGrid.width - 64))
            spacing: 10
            Label {
                text: qsTr("Recover %1 over SSH. The host must be awake and reachable. Restarting can interrupt active streams.").arg(hostRecoveryDialog.hostName)
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
            Label {
                text: qsTr("First configure and trust a restricted OpenSSH Host alias on this computer and install the host recovery helper. Pairing alone does not authorize SSH.")
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
            TextField {
                id: recoveryAliasField
                objectName: "recoveryAliasField"
                placeholderText: qsTr("SSH Host alias (e.g. home-recovery)")
                maximumLength: 128
                enabled: !hostRecoveryDialog.running
                Layout.fillWidth: true
            }
            BusyIndicator {
                visible: hostRecoveryDialog.running
                running: visible
                Layout.alignment: Qt.AlignHCenter
            }
            Label {
                visible: hostRecoveryDialog.recoveryMessage.length > 0
                text: hostRecoveryDialog.recoveryMessage
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
            Button {
                objectName: "checkHostRecoveryButton"
                text: qsTr("Check recovery connection")
                enabled: !hostRecoveryDialog.running && recoveryAliasField.text.length > 0
                Layout.fillWidth: true
                onClicked: {
                    hostRecoveryDialog.running = true
                    hostRecoveryDialog.recoveryMessage = qsTr("Checking recovery connection…")
                    var error = computerModel.checkRecoveryHost(hostRecoveryDialog.uuid, recoveryAliasField.text)
                    if (error) {
                        hostRecoveryDialog.running = false
                        hostRecoveryDialog.recoveryMessage = error
                    }
                }
            }
            RowLayout {
                Button {
                    objectName: "confirmHostRecoveryButton"
                    text: qsTr("Start / Restart")
                    enabled: !hostRecoveryDialog.running && recoveryAliasField.text.length > 0
                    onClicked: {
                        hostRecoveryDialog.running = true
                        hostRecoveryDialog.recoveryMessage = qsTr("Requesting recovery…")
                        var error = computerModel.recoverHost(hostRecoveryDialog.uuid, recoveryAliasField.text)
                        if (error) {
                            hostRecoveryDialog.running = false
                            hostRecoveryDialog.recoveryMessage = error
                        }
                    }
                }
                Button {
                    text: qsTr("Close")
                    enabled: !hostRecoveryDialog.running
                    onClicked: hostRecoveryDialog.close()
                }
            }
        }
    }

    NavigableMessageDialog {
        id: networkTestDialog
        property bool queued: false
        title: qsTr("Network test")
        standardButtons: Dialog.Yes | Dialog.No
        text: queued ? qsTr("A network check is queued for your next primary stream. Cancel that check?") :
              qsTr("Queue a network check for your next stream? Connect to the PC you want to test, then play with movement on screen. After a short warm-up, Vibelight observes 20 seconds of streaming. This does not measure maximum download speed.\n\nTurn off automatic bitrate or enable bitrate lock before connecting. Results and Apply and lock are in the streaming menu under Tools & session. Applying a recommendation affects the next connection only. No settings change automatically.")
        onAccepted: {
            SystemProperties.queueNetworkTest(!queued)
            networkTestButton.forceActiveFocus()
        }
        onRejected: networkTestButton.forceActiveFocus()
    }

    ErrorMessageDialog {
        id: errorDialog

        // Using Setup-Guide here instead of Troubleshooting because it's likely that users
        // will arrive here by forgetting to enable GameStream or not forwarding ports.
        helpUrl: "https://github.com/moonlight-stream/moonlight-docs/wiki/Setup-Guide"
    }

    NavigableMessageDialog {
        id: hostAuthWaitDialog
        objectName: "hostAuthWaitDialog"
        title: qsTr("Checking host access")
        text: qsTr("Checking whether this computer requires two-factor verification…")
        showSpinner: true
        standardButtons: Dialog.Cancel
        closePolicy: Popup.NoAutoClose
        onRejected: pcGrid.cancelHostSelection()
    }

    NavigableDialog {
        id: hostTwoFactorDialog
        objectName: "hostTwoFactorDialog"
        title: qsTr("Two-factor code")
        property string message
        standardButtons: Dialog.Ok | Dialog.Cancel
        closePolicy: Popup.CloseOnEscape
        onOpened: {
            hostTwoFactorCode.text = ""
            hostTwoFactorCode.forceActiveFocus()
        }
        onRejected: pcGrid.cancelHostSelection()
        onAccepted: {
            var code = hostTwoFactorCode.text.trim()
            hostTwoFactorCode.text = ""
            if (!code) {
                message = qsTr("Enter a code from your authenticator or a backup code.")
                Qt.callLater(function() { if (pcGrid.hostAuthPending) hostTwoFactorDialog.open() })
                return
            }
            if (pcGrid.hostAuthPending && pcGrid.hostAuthIndex >= 0) {
                hostAuthWaitDialog.open()
                computerModel.checkTwoFactorForComputer(pcGrid.hostAuthIndex, code)
            }
        }
        Column {
            spacing: 12
            width: 380
            Label {
                width: parent.width
                wrapMode: Text.Wrap
                text: hostTwoFactorDialog.message
            }
            TextField {
                id: hostTwoFactorCode
                objectName: "hostTwoFactorCode"
                width: parent.width
                maximumLength: 16
                echoMode: TextInput.Password
                inputMethodHints: Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase
                placeholderText: qsTr("123456")
                onAccepted: hostTwoFactorDialog.accept()
            }
        }
    }

    NavigableMessageDialog {
        id: pairDialog
        closePolicy: Popup.CloseOnEscape

        // don't allow edits to the rest of the window while open
        property string pin : "0000"
        // The first sentence keeps its source text so existing translations still apply.
        // Vibebeam is named first; Sunshine and Apollo follow as alternatives.
        text:qsTr("Please enter %1 on your host PC. This dialog will close when pairing is completed.").arg(pin)+"\n\n"+
             //: Product names (Vibebeam, Sunshine, Apollo) are not translated.
             qsTr("On a Vibebeam host, enter the PIN in the Vibebeam web UI.")+"\n\n"+
             //: Product names (Vibebeam, Sunshine, Apollo) are not translated.
             qsTr("Running Sunshine or Apollo instead? Enter the PIN in that host's web UI.")
        standardButtons: Dialog.Cancel
        onRejected: {
            // FIXME: We should interrupt pairing here
        }
    }

    NavigableMessageDialog {
        id: deletePcDialog
        // don't allow edits to the rest of the window while open
        property int pcIndex : -1
        property string pcName : ""
        text: qsTr("Are you sure you want to remove '%1'?").arg(pcName)
        standardButtons: Dialog.Yes | Dialog.No

        onAccepted: {
            computerModel.deleteComputer(pcIndex)
        }
    }

    NavigableMessageDialog {
        id: testConnectionDialog
        closePolicy: Popup.CloseOnEscape
        standardButtons: Dialog.Ok

        onAboutToShow: {
            testConnectionDialog.text = qsTr("Vibelight is testing your network connection to determine if any required ports are blocked.") + "\n\n" + qsTr("This may take a few seconds…")
            showSpinner = true
        }

        function connectionTestComplete(result, blockedPorts)
        {
            if (result === -1) {
                text = qsTr("The network test could not be performed because none of Vibelight's connection testing servers were reachable from this PC. Check your Internet connection or try again later.")
                imageSrc = "qrc:/res/baseline-warning-24px.svg"
            }
            else if (result === 0) {
                text = qsTr("This network does not appear to be blocking Vibelight. If you still have trouble connecting, check your PC's firewall settings.") + "\n\n" + qsTr("If you are trying to stream over the Internet, install the Moonlight Internet Hosting Tool on your gaming PC and run the included Internet Streaming Tester to check your gaming PC's Internet connection.")
                imageSrc = "qrc:/res/baseline-check_circle_outline-24px.svg"
            }
            else {
                text = qsTr("Your PC's current network connection seems to be blocking Vibelight. Streaming over the Internet may not work while connected to this network.") + "\n\n" + qsTr("The following network ports were blocked:") + "\n"
                text += blockedPorts
                imageSrc = "qrc:/res/baseline-error_outline-24px.svg"
            }

            // Stop showing the spinner and show the image instead
            showSpinner = false
        }
    }

    BottleneckDialog {
        id: bottleneckDialog
        profileModel: computerModel
    }

    HostProfileDialog {
        id: hostProfileDialog
        objectName: "hostProfileDialog"
        profileModel: computerModel
        globalBitrateKbps: StreamingPreferences.bitrateKbps
        presetSource: StreamingPreferences
        onAboutToShow: {
            SystemProperties.refreshDisplays()
            var fastest = 0
            for (var i = 0, hz; (hz = SystemProperties.getRefreshRate(i)) > 0; i++) fastest = Math.max(fastest, hz)
            refreshHz = fastest
        }
    }

    NavigableDialog {
        id: renamePcDialog
        property string label: qsTr("Enter the new name for this PC:")
        property string originalName
        property int pcIndex : -1;

        standardButtons: Dialog.Ok | Dialog.Cancel

        onOpened: {
            // Force keyboard focus on the textbox so keyboard navigation works
            editText.forceActiveFocus()
        }

        onClosed: {
            editText.clear()
        }

        onAccepted: {
            if (editText.text) {
                computerModel.renameComputer(pcIndex, editText.text)
            }
        }

        ColumnLayout {
            Label {
                text: renamePcDialog.label
                font.bold: true
            }

            TextField {
                id: editText
                placeholderText: renamePcDialog.originalName
                Layout.fillWidth: true
                focus: true

                Keys.onReturnPressed: {
                    renamePcDialog.accept()
                }

                Keys.onEnterPressed: {
                    renamePcDialog.accept()
                }
            }
        }
    }

    NavigableDialog {
        id: chooseMonitorDialog
        property int pcIndex: -1
        property string problem: ""
        property var monitorIds: []

        function monitorsReady(computerIndex, ids, names, current, error) {
            pcIndex = computerIndex
            problem = error
            monitorIds = ["", "@virtual"].concat(ids)
            monitorCombo.model = [qsTr("Let the PC decide"), qsTr("Virtual display")].concat(names)
            var at = monitorIds.indexOf(current)
            monitorCombo.currentIndex = at >= 0 ? at : 0
            open()
        }

        standardButtons: problem ? Dialog.Ok : (Dialog.Ok | Dialog.Cancel)

        onAccepted: {
            if (!problem && pcIndex >= 0) {
                computerModel.setMonitorForComputer(pcIndex, monitorIds[monitorCombo.currentIndex])
            }
        }

        ColumnLayout {
            Label {
                text: chooseMonitorDialog.problem ? chooseMonitorDialog.problem
                                                  : qsTr("Which monitor should this PC stream? \"Virtual display\" asks the host for a separate virtual screen. Applies the next time you start a stream.")
                font.bold: true
                wrapMode: Text.Wrap
                Layout.maximumWidth: 420
            }

            ComboBox {
                id: monitorCombo
                visible: !chooseMonitorDialog.problem
                Layout.fillWidth: true
                focus: true
            }
        }
    }

    NavigableMessageDialog {
        id: showPcDetailsDialog
        property string pcDetails : "";
        text: showPcDetailsDialog.pcDetails
        imageSrc: "qrc:/res/baseline-help_outline-24px.svg"
        standardButtons: Dialog.Ok
    }

    ScrollBar.vertical: ScrollBar {}
}
