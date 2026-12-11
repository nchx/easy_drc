import QtQuick
import EasyDRC 1.0

// 无边框窗口的最小化/最大化/关闭按钮。
Item {
    id: root
    property string glyph: ""
    property bool danger: false
    signal clicked()

    implicitWidth: 34
    implicitHeight: 28
    width: implicitWidth
    height: implicitHeight

    Rectangle {
        anchors.fill: parent
        radius: 3
        color: pointer.containsMouse
               ? (root.danger ? Theme.dangerHover : Theme.hoverBg)
               : "transparent"
    }

    Text {
        anchors.centerIn: parent
        text: root.glyph
        color: pointer.containsMouse && root.danger ? Theme.textOnAccent : Theme.textSecondary
        font.family: Theme.fontFamily
        font.pixelSize: 15
    }

    MouseArea {
        id: pointer
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: root.clicked()
    }
}
