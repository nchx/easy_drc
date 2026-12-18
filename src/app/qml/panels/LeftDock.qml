import QtQuick
import QtQuick.Layouts
import EasyDRC 1.0
import "../components"
import "."

// 左侧停靠栏：标签条 + 可保留状态的 StackLayout。
// 显隐和分隔条由外层 QML DockPanel/SplitView 管理。
Item {
    id: dock
    required property ProjectWorkspace workspace
    readonly property int panelIndex: workspace.activePanel === "图层" ? 1 : 0
    implicitWidth: Theme.dockWidth
    signal exportBoard3DStepRequested(string modelKey)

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
        currentIndex: dock.panelIndex
        onTabRequested: function(index) {
            dock.workspace.activePanel = index === 1 ? "图层" : "工程";
        }
    }

    StackLayout {
        anchors.top: tabs.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        currentIndex: dock.panelIndex

        ProjectPanel {
            workspace: dock.workspace
            onExportBoard3DStepRequested:
                dock.exportBoard3DStepRequested(modelKey)
        }
        LayerPanel {
            objectName: "layerPanel"
            session: dock.workspace.currentSession
        }
    }
}
