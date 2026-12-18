import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import EasyDRC 1.0
import "../components"

// 文档标签条：和文档区窗格共用 workspace.documentViews，页签与窗格一一对应。
Rectangle {
    id: root
    objectName: "documentTabsBar"

    required property ProjectWorkspace workspace

    readonly property var tabItems: workspace.documentViews
    readonly property int activeTabIndex: {
        for (let index = 0; index < tabItems.length; ++index) {
            if (tabItems[index].viewKey === workspace.activeDocumentViewKey)
                return index;
        }
        return -1;
    }

    implicitHeight: Theme.dockTabHeight
    color: Theme.chromeBg
    visible: tabItems.length > 0
    clip: true

    function viewTitle(view) {
        const session = view.session;
        if (!session)
            return view.title || "";
        return view.kind === "3d"
                ? session.jobName + " · 3D · "
                  + (view.stepName || session.stepName)
                : session.jobName + " · 2D";
    }

    function viewToolTip(view) {
        const session = view.session;
        if (!session)
            return view.toolTip || "";
        return session.sourcePath + "\n"
                + (view.kind === "3d"
                   ? (view.stepName || session.stepName) : session.stepName)
                + " · "
                + (view.kind === "3d" ? "3D 视图" : "2D 视图");
    }

    function activateTab(index) {
        if (index < 0 || index >= tabItems.length)
            return;
        workspace.activateDocumentView(tabItems[index].viewKey);
    }

    function closeTab(index) {
        if (index < 0 || index >= tabItems.length)
            return;
        workspace.closeDocumentView(tabItems[index].viewKey);
    }

    TabBar {
        id: tabs
        objectName: "documentTabs"
        anchors.fill: parent
        clip: true
        currentIndex: root.activeTabIndex
        background: null

        Repeater {
            model: root.tabItems

            TabButton {
                id: tab
                required property int index
                required property var modelData

                objectName: "documentTab_" + index
                text: root.viewTitle(modelData)
                checkable: true
                autoExclusive: true
                checked: root.activeTabIndex === index
                implicitHeight: Theme.dockTabHeight
                leftPadding: 10
                rightPadding: 8
                onClicked: root.activateTab(index)

                ToolTip.visible: hovered
                ToolTip.text: root.viewToolTip(modelData)
                ToolTip.delay: 500

                contentItem: RowLayout {
                    spacing: 7

                    Rectangle {
                        Layout.preferredWidth: 26
                        Layout.preferredHeight: 18
                        radius: 4
                        color: tab.checked ? Theme.selectedBg : "transparent"
                        border.width: 1
                        border.color: modelData.kind === "3d"
                                      ? Theme.accentBorder : Theme.controlBorder

                        Text {
                            anchors.centerIn: parent
                            text: modelData.kind === "3d" ? "3D" : "2D"
                            color: tab.checked ? Theme.textPrimary : Theme.textSecondary
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.fontTiny
                            font.bold: true
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        text: tab.text
                        color: tab.checked ? Theme.textPrimary : Theme.textSecondary
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.fontBody
                        elide: Text.ElideRight
                    }

                    CloseIconButton {
                        objectName: "documentTabClose_" + index
                        visible: modelData.closeable
                        Layout.preferredWidth: 16
                        Layout.preferredHeight: 16
                        onClicked: root.closeTab(index)
                        ToolTip.visible: hovered
                        ToolTip.text: "关闭视图"
                        ToolTip.delay: 500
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

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 1
        color: Theme.chromeLine
    }
}
