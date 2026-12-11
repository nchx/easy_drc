import QtQuick
import EasyDRC 1.0

// 纯文字按钮：状态栏、图层面板工具条、标题栏里的轻量操作共用。
Item {
    id: root
    property string text
    property color textColor: Theme.textSecondary
    property color hoverTextColor: Theme.textPrimary
    property int horizontalAlignment: Text.AlignHCenter
    property int fontPixelSize: Theme.fontBody
    property bool bold: false
    signal clicked()

    implicitWidth: label.implicitWidth + 8
    implicitHeight: 24
    width: implicitWidth
    height: implicitHeight

    Text {
        id: label
        anchors.fill: parent
        horizontalAlignment: root.horizontalAlignment
        verticalAlignment: Text.AlignVCenter
        text: root.text
        color: pointer.containsMouse ? root.hoverTextColor : root.textColor
        font.family: Theme.fontFamily
        font.pixelSize: root.fontPixelSize
        font.bold: root.bold
        elide: Text.ElideRight
    }

    MouseArea {
        id: pointer
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: root.clicked()
    }
}
