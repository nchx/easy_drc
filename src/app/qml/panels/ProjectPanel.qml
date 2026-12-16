import QtQuick
import QtQuick.Controls
import EasyDRC 1.0
import "../components"

// “工程”标签页：ODB++ Steps、器件、网络、3D 模型、参考结构、空间约束。
Item {
    id: root
    required property ProjectWorkspace workspace

    ListView {
        id: list
        anchors.fill: parent
        anchors.topMargin: 6
        anchors.bottomMargin: 6
        clip: true
        model: root.workspace.projectsTree
        boundsBehavior: Flickable.StopAtBounds

        delegate: TreeRow {
            label: model.label
            badge: model.badge
            nodeKind: model.kind
            depth: model.depth
            expanded: model.expanded
            expandable: model.expandable
            selected: model.selected
            muted: model.muted
            dot: model.dot
            projectActive: model.projectActive
            onToggled: root.workspace.projectsTree.toggle(index)
            onCloseRequested: root.workspace.projectsTree.close(index)
            onActivated: {
                if (model.kind === "step")
                    root.workspace.currentSession.activateStep(model.label);
                else if (model.kind === "item")
                    root.workspace.currentSession.selectTreeObject(model.key);
            }
        }

        ScrollBar.vertical: PanelScrollBar { flickable: list }
    }
}
