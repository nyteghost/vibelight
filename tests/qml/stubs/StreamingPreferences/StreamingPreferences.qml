pragma Singleton
import QtQuick 2.9
QtObject {
    property int bitrateKbps: 20000
    function qualityPresets(width, height, refreshHz) { return [] }
}
