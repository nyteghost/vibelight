pragma Singleton
import QtQuick 2.9
QtObject {
    property int bitrateKbps: 20000
    signal recentUiAppsChanged(string hostUuid)
    property string uiLastHostUuid: ""
    property var recentApps: ({})
    function recentUiApps(hostUuid) { return recentApps[hostUuid] || [] }
    function qualityPresets(width, height, refreshHz) { return [] }
}
