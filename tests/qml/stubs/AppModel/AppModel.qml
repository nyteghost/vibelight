import QtQuick 2.9
import Session 1.0
ListModel {
    signal computerLost()
    property Component sessionFactory: Component { Session {} }
    ListElement { name: "Desktop"; appid: 1; boxart: ""; running: false; hidden: false; isAppCollectorGame: false; directLaunch: false }
    function initialize(manager, index, hidden) {
        append({ name: "Racing", appid: 2, boxart: "", running: false, hidden: false, isAppCollectorGame: false, directLaunch: false })
        append({ name: "Space", appid: 3, boxart: "", running: false, hidden: false, isAppCollectorGame: false, directLaunch: false })
    }
    function getDirectLaunchAppIndex() { return -1 }
    property int runningId: 0
    function getRunningAppId() { return runningId }
    function indexOfApp(appId) { for (var i = 0; i < count; i++) if (get(i).appid === appId) return i; return -1 }
    function getRunningAppName() { return "" }
    function setAppDirectLaunch(index, enabled) { setProperty(index, "directLaunch", enabled) }
    function setAppHidden(index, enabled) { setProperty(index, "hidden", enabled) }
    function createSessionForApp(index) { return sessionFactory.createObject(null) }
}
