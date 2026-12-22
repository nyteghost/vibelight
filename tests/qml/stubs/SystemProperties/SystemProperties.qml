pragma Singleton
import QtQuick 2.9
QtObject { 
    function waitForAsyncLoad() {}
    function refreshDisplays() {}
    function getRefreshRate(index) { return [60, 120][index] || 0 }
}
