import QtQuick
import EasyDRC 1.0
import "panels"

CanvasView {
    autoFitOnResize: true

    Rectangle {
        anchors.fill: parent
        z: -1
        color: Theme.windowBg
    }
}
