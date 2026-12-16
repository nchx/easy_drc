import QtQuick
import EasyDRC 1.0

// 紧凑文字标签条。当前标签由业务状态驱动，点击后通过信号交给外层处理。
Item {
    id: root
    property var tabTitles: ["工程", "图层"]
    property int currentIndex: 0
    signal tabRequested(int index)

    implicitHeight: Theme.dockTabHeight
    height: Theme.dockTabHeight

    Row {
        x: 12
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        spacing: 22

        Repeater {
            model: root.tabTitles

            delegate: Item {
                id: tab
                required property int index
                required property string modelData

                width: tabLabel.implicitWidth + 10
                height: root.height
                property bool active: root.currentIndex === index

                Text {
                    id: tabLabel
                    anchors.centerIn: parent
                    text: modelData
                    color: tab.active ? Theme.textPrimary : Theme.textSecondary
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fontBody
                    font.bold: tab.active
                }

                Rectangle {
                    visible: tab.active
                    anchors.bottom: parent.bottom
                    anchors.horizontalCenter: parent.horizontalCenter
                    width: tabLabel.implicitWidth + 8
                    height: 2
                    radius: 1
                    color: Theme.accent
                    z: 2
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.tabRequested(index)
                }
            }
        }
    }

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 1
        color: Theme.panelLine
    }
}
