import QtQuick
import QtQuick.Controls
import EasyDRC 1.0
import "../components"

// “工程”标签页：ODB++ Steps、器件、网络、3D 模型、参考结构、空间约束。
Item {
    id: root
    required property ProjectSession session
    signal closeProjectRequested()

    ListView {
        id: list
        anchors.fill: parent
        anchors.topMargin: 6
        anchors.bottomMargin: 6
        clip: true
        model: root.session.tree
        boundsBehavior: Flickable.StopAtBounds

        delegate: TreeRow {
            label: model.label
            detail: model.detail
            badge: model.badge
            nodeKind: model.kind
            depth: model.depth
            expanded: model.expanded
            expandable: model.expandable
            selected: model.selected
            muted: model.muted
            dot: model.dot
            onToggled: root.session.toggleTreeNode(index)
            onCloseRequested: root.closeProjectRequested()
            onActivated: {
                if (model.kind === "step")
                    root.session.activateStep(model.label);
                else
                    root.session.selectTreeObject(model.key);
            }
        }

        ScrollBar.vertical: ScrollBar {
            width: 6
            policy: ScrollBar.AsNeeded
            background: Item {}
            contentItem: Rectangle {
                implicitWidth: 4
                radius: 2
                color: Theme.controlBorder
                opacity: parent && parent.pressed ? 0.95 : 0.6
            }
        }
    }
}
