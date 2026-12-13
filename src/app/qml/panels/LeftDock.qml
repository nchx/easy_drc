import QtQuick
import QtQuick.Layouts
import EasyDRC 1.0
import "../components"
import "."

// 左侧停靠栏：标签条 + 可保留状态的 StackLayout。
// 停靠、浮动和关闭由外层 QDockWidget 管理。
Item {
    id: dock
    required property ProjectWorkspace workspace
    implicitWidth: Theme.dockWidth

    Rectangle {
        anchors.fill: parent
        color: Theme.panelBg
    }

    Rectangle {
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: 1
        color: Theme.panelLine
    }

    PanelTabs {
        id: tabs
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        activeTab: dock.workspace.activePanel
        onTabRequested: function(name) { dock.workspace.activePanel = name; }
    }

    StackLayout {
        anchors.top: tabs.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        currentIndex: dock.workspace.activePanel === "工程" ? 0 : 1

        ProjectPanel {
            session: dock.workspace.currentSession
            onCloseProjectRequested: dock.workspace.closeProject(dock.workspace.activeIndex)
        }
        LayerPanel {
            session: dock.workspace.currentSession
        }
    }
}
