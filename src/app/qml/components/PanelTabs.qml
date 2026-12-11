import QtQuick
import EasyDRC 1.0

// 侧栏的“工程 / 图层”标签条。纯受控组件：activeTab 由 Session 驱动，
// 切换和关闭都以信号抛给外层，便于以后增加第三个面板。
Item {
    id: root
    property string activeTab: "工程"
    signal tabRequested(string name)
    signal closeRequested()

    implicitHeight: Theme.dockTabHeight
    height: Theme.dockTabHeight

    Row {
        x: 12
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        spacing: 22

        Repeater {
            model: ["工程", "图层"]

            delegate: Item {
                id: tab
                width: tabLabel.implicitWidth + 10
                height: root.height
                property bool active: root.activeTab === modelData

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
                    onClicked: root.tabRequested(modelData)
                }
            }
        }
    }

    Text {
        anchors.right: parent.right
        anchors.rightMargin: 14
        anchors.verticalCenter: parent.verticalCenter
        text: "×"
        color: closePointer.containsMouse ? Theme.textPrimary : Theme.textMuted
        font.family: Theme.fontFamily
        font.pixelSize: 16

        MouseArea {
            id: closePointer
            anchors.fill: parent
            anchors.margins: -6
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: root.closeRequested()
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
