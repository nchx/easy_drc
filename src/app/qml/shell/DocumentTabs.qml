import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import EasyDRC 1.0
import "../components"

// 多工程标签条。每个工程保留独立画布，切换活动工程由 ProjectWorkspace 驱动。
Rectangle {
    id: root

    required property ProjectWorkspace workspace

    implicitHeight: Theme.dockTabHeight
    color: Theme.chromeBg
    visible: workspace.projects.length > 0
    clip: true

    TabBar {
        id: tabs
        objectName: "documentTabs"
        anchors.fill: parent
        clip: true
        currentIndex: root.workspace.activeIndex
        background: null

        onCurrentIndexChanged: {
            if (currentIndex >= 0 && currentIndex !== root.workspace.activeIndex)
                root.workspace.activateProject(currentIndex);
        }

        Repeater {
            model: root.workspace.projects

            TabButton {
                id: tab
                required property var modelData

                text: modelData.title
                checkable: true
                autoExclusive: true
                implicitHeight: Theme.dockTabHeight
                leftPadding: 10
                rightPadding: 8

                ToolTip.visible: hovered
                ToolTip.text: modelData.path
                ToolTip.delay: 500

                contentItem: RowLayout {
                    spacing: 7

                    Text {
                        Layout.fillWidth: true
                        text: tab.text
                        color: tab.checked ? Theme.textPrimary : Theme.textSecondary
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.fontBody
                        elide: Text.ElideRight
                    }

                    CloseIconButton {
                        Layout.preferredWidth: 16
                        Layout.preferredHeight: 16
                        onClicked: root.workspace.closeProject(index)
                    }
                }

                background: Rectangle {
                    color: tab.checked ? Theme.tabBg
                                       : (tab.hovered ? Theme.hoverBg : "transparent")
                    border.width: 0

                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: tab.checked ? 2 : 0
                        color: Theme.accent
                    }
                }
            }
        }
    }

    Connections {
        target: root.workspace
        function onActiveProjectChanged() {
            if (tabs.currentIndex !== root.workspace.activeIndex)
                tabs.currentIndex = root.workspace.activeIndex;
        }
    }

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 1
        color: Theme.chromeLine
    }
}
