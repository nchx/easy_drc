import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQml
import EasyDRC 1.0
import "."

// ApplicationWindow.menuBar 使用的自定义菜单栏：左侧菜单，右侧工程操作。
Rectangle {
    id: root

    required property ProjectWorkspace workspace

    signal openDirectoryRequested()
    signal openArchiveRequested()
    signal aboutRequested()
    signal manageDfmRequested()

    implicitHeight: Theme.titleBarHeight
    color: Theme.chromeBg

    function openMenu(name) {
        switch (String(name).toLowerCase()) {
        case "file":
            fileMenu.open();
            return true;
        case "view":
            viewMenu.open();
            return true;
        case "help":
            helpMenu.open();
            return true;
        default:
            return false;
        }
    }

    Action {
        id: closeProjectAction
        objectName: "closeProject"
        text: "关闭工程"
        enabled: root.workspace.currentSession.hasProject
        shortcut: StandardKey.Close
        onTriggered: root.workspace.closeActiveProject()
    }

    Action {
        id: openArchiveAction
        objectName: "openArchive"
        text: "打开 ODB++ 归档…"
        shortcut: StandardKey.Open
        onTriggered: root.openArchiveRequested()
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        MenuBar {
            id: menuBar
            Layout.fillHeight: true
            Layout.preferredWidth: implicitWidth
            spacing: 0
            palette.window: Theme.chromeBg
            palette.windowText: Theme.textPrimary
            palette.base: Theme.panelBg
            palette.text: Theme.textPrimary
            palette.button: Theme.chromeBg
            palette.buttonText: Theme.textPrimary
            palette.highlight: Theme.selectedBg
            palette.highlightedText: Theme.textPrimary
            palette.light: Theme.selectedBg
            palette.midlight: Theme.hoverBg
            palette.mid: Theme.controlBorder
            palette.dark: Theme.chromeLine

            background: Rectangle {
                color: "transparent"
            }

            delegate: MenuBarItem {
                id: menuItem
                implicitHeight: menuBar.height
                leftPadding: 11
                rightPadding: 11
                contentItem: Text {
                    text: menuItem.text
                    color: menuItem.highlighted ? Theme.textPrimary : Theme.textSecondary
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fontBody
                    verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle {
                    color: menuItem.down || menuItem.highlighted ? Theme.selectedBg : "transparent"
                }
            }

            AppMenu {
                id: fileMenu
                objectName: "fileMenu"
                title: "文件"

                MenuItem {
                    objectName: "openDirectory"
                    text: "打开 ODB++ 目录…"
                    onTriggered: root.openDirectoryRequested()
                }
                MenuItem {
                    action: openArchiveAction
                }
                MenuSeparator {}
                MenuItem {
                    action: closeProjectAction
                }
            }

            AppMenu {
                id: viewMenu
                objectName: "viewMenu"
                title: "视图"

                MenuItem {
                    id: projectDockItem
                    objectName: "projectDockAction"
                    text: "工程 / 图层"
                    checkable: true
                    onTriggered: root.workspace.leftDockVisible = checked
                }
                MenuItem {
                    id: outputDockItem
                    objectName: "outputDockAction"
                    text: "日志 / 检查结果"
                    checkable: true
                    onTriggered: root.workspace.outputVisible = checked
                }
            }

            AppMenu {
                id: helpMenu
                objectName: "helpMenu"
                title: "帮助"

                MenuItem {
                    text: "关于 EasyDRC"
                    onTriggered: root.aboutRequested()
                }
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
        }

        HeaderControls {
            Layout.fillHeight: true
            workspace: root.workspace

            onOpenDirectoryRequested: root.openDirectoryRequested()
            onOpenArchiveRequested: root.openArchiveRequested()
            onManageDfmRequested: root.manageDfmRequested()
        }
    }

    Binding {
        target: projectDockItem
        property: "checked"
        value: root.workspace.leftDockVisible
        restoreMode: Binding.RestoreBindingOrValue
    }

    Binding {
        target: outputDockItem
        property: "checked"
        value: root.workspace.outputVisible
        restoreMode: Binding.RestoreBindingOrValue
    }

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 1
        color: Theme.chromeLine
    }
}
