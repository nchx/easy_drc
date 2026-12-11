import QtQuick
import QtQuick.Layouts
import EasyDRC 1.0
import "../components"
import "."

// 左侧停靠栏：标签条 + 可保留状态的 StackLayout。
// 关闭按钮只改变 Session.leftDockVisible，视图菜单共用同一状态。
Item {
    id: dock
    required property ProjectSession session
    implicitWidth: Theme.dockWidth
    width: Theme.dockWidth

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
        activeTab: dock.session.activePanel
        onTabRequested: function(name) { dock.session.activePanel = name; }
        onCloseRequested: dock.session.leftDockVisible = false
    }

    StackLayout {
        anchors.top: tabs.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        currentIndex: dock.session.activePanel === "工程" ? 0 : 1

        ProjectPanel {
            session: dock.session
        }
        LayerPanel {
            session: dock.session
        }
    }
}
