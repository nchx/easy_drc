import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import EasyDRC 1.0
import "../components"

// 主菜单右侧的工程级操作区。
RowLayout {
    id: root

    required property ProjectWorkspace workspace
    readonly property ProjectSession session: workspace.currentSession

    signal openDirectoryRequested()
    signal openArchiveRequested()
    signal manageDfmRequested()

    spacing: 5
    onSessionChanged: unitBox.syncUnit()

    function popupMenu(menu, item) {
        const point = item.mapToItem(Overlay.overlay, 0, item.height);
        menu.popup(point.x, point.y);
    }

    TextButton {
        id: addButton
        Layout.preferredWidth: 25
        Layout.preferredHeight: 26
        width: 25
        height: 26
        text: "+"
        fontPixelSize: 17
        textColor: Theme.textSecondary
        onClicked: root.popupMenu(addMenu, addButton)

        AppMenu {
            id: addMenu
            parent: Overlay.overlay

            MenuItem {
                text: "打开 ODB++ 目录…"
                onTriggered: root.openDirectoryRequested()
            }
            MenuItem {
                text: "打开 ODB++ 归档…"
                onTriggered: root.openArchiveRequested()
            }
        }
    }

    Rectangle {
        Layout.preferredWidth: 1
        Layout.preferredHeight: 18
        color: Theme.chromeLine
    }

    AppComboBox {
        id: unitBox
        objectName: "displayUnit"
        Layout.preferredWidth: 72
        Layout.preferredHeight: 26
        implicitHeight: 26
        font.pixelSize: Theme.fontBody
        model: ["mm", "mil", "inch"]
        enabled: root.session.hasProject

        function syncUnit() {
            const index = model.indexOf(root.session.unit);
            if (index >= 0 && currentIndex !== index)
                currentIndex = index;
        }

        Component.onCompleted: syncUnit()
        onActivated: {
            if (root.session)
                root.session.unit = currentText;
        }

        Connections {
            target: root.session
            function onUnitChanged() { unitBox.syncUnit(); }
        }
    }

    TextButton {
        id: ruleButton
        Layout.preferredWidth: Math.min(226, implicitWidth)
        Layout.preferredHeight: 26
        height: 26
        enabled: root.session.hasProject && !root.session.dfmBusy
        text: root.session.ruleGroupName
        fontPixelSize: Theme.fontBody
        textColor: enabled ? Theme.textSecondary : Theme.textMuted
        onClicked: root.popupMenu(ruleMenu, ruleButton)

        AppMenu {
            id: ruleMenu
            parent: Overlay.overlay
            width: 260

            // Menu 不是 Item，动态菜单项用 Instantiator 显式插入。
            Instantiator {
                model: root.session.ruleGroupChoices

                delegate: MenuItem {
                    required property var modelData
                    text: modelData.name
                    checkable: true
                    checked: modelData.active
                    onTriggered: root.session.setRuleGroup(modelData.name)
                }

                onObjectAdded: function(index, object) {
                    ruleMenu.insertItem(index, object);
                }
                onObjectRemoved: function(index, object) {
                    ruleMenu.removeItem(object);
                }
            }
        }
    }

    TextButton {
        objectName: "executeDfm"
        Layout.preferredWidth: 54
        Layout.preferredHeight: 26
        height: 26
        text: root.session.dfmBusy ? "取消" : "执行"
        fontPixelSize: Theme.fontBody
        bold: root.session.dfmBusy
        textColor: root.session.hasProject ? Theme.accent : Theme.textMuted
        enabled: root.session.hasProject
        onClicked: {
            if (!root.session.hasProject)
                return;
            if (!root.session.dfmBusy)
                root.workspace.showOutput(ProjectWorkspace.LogTab);
            root.session.toggleDfm();
        }
    }

    TextButton {
        objectName: "manageDfm"
        Layout.preferredWidth: 88
        Layout.preferredHeight: 26
        height: 26
        text: "规则管理器"
        fontPixelSize: Theme.fontBody
        textColor: enabled ? Theme.textSecondary : Theme.textMuted
        enabled: root.session.hasProject && !root.session.dfmBusy
        onClicked: root.manageDfmRequested()
    }
}
