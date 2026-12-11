import QtQuick
import EasyDRC 1.0

// 统一的方形勾选框：既用于图层面板，也可用于其他集合型面板。
Item {
    id: root
    property bool checked: false
    signal toggled(bool checked)

    implicitWidth: 18
    implicitHeight: 18
    width: implicitWidth
    height: implicitHeight

    Rectangle {
        anchors.fill: parent
        radius: 3
        color: root.checked ? Theme.checkBg : "transparent"
        border.width: 1
        border.color: root.checked ? Theme.checkBorder : Theme.checkBorderMuted
        antialiasing: true
    }

    Text {
        anchors.centerIn: parent
        visible: root.checked
        text: "✓"
        color: Theme.textOnAccent
        font.family: Theme.fontFamily
        font.pixelSize: 12
        font.bold: true
    }

    MouseArea {
        anchors.fill: parent
        cursorShape: Qt.PointingHandCursor
        onClicked: root.toggled(!root.checked)
    }
}
