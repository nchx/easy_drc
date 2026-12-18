import QtQuick
import QtQuick.Layouts
import EasyDRC 1.0

// 工程树的扁平行。展开/折叠、选中与徽标都由模型驱动；
// 这里只负责缩进、图形与命中区域。
Item {
    id: root
    property string label
    property string badge
    property string nodeKind: "item"
    property int depth: 0
    property bool expanded: false
    property bool expandable: false
    property bool selected: false
    property bool muted: false
    property bool dot: false
    property bool projectActive: false
    signal toggled()
    signal activated()
    signal closeRequested()
    signal contextMenuRequested(real x, real y)

    implicitHeight: Theme.treeRowHeight
    height: Theme.treeRowHeight
    width: parent ? parent.width : 0

    Rectangle {
        anchors.fill: parent
        anchors.leftMargin: 8
        anchors.rightMargin: 8
        radius: Theme.radiusLarge
        color: root.selected ? Theme.selectedBg
                             : (pointer.containsMouse ? Theme.hoverBg
                                : (root.projectActive && root.nodeKind === "job"
                                   ? Theme.panelBandBg : "transparent"))
        antialiasing: true
    }

    MouseArea {
        id: pointer
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        onClicked: function(mouse) {
            if (mouse.button === Qt.RightButton) {
                root.contextMenuRequested(mouse.x, mouse.y);
                return;
            }
            if (root.expandable)
                root.toggled();
            else if (root.nodeKind === "step" || root.nodeKind === "item" ||
                     root.nodeKind === "board")
                root.activated();
        }
    }

    RowLayout {
        x: 12 + root.depth * 16
        width: root.width - x - 10
        height: root.height
        spacing: 8

        Item {
            Layout.preferredWidth: 16
            Layout.preferredHeight: 16

            Rectangle {
                visible: root.expandable
                anchors.centerIn: parent
                width: 16
                height: 16
                radius: 4
                color: "transparent"
                border.width: 1
                border.color: root.selected ? Theme.accentBorder : Theme.controlBorder
                antialiasing: true

                Text {
                    anchors.centerIn: parent
                    text: root.expanded ? "−" : "+"
                    color: root.selected ? Theme.textPrimary : Theme.textSecondary
                    font.family: Theme.fontFamily
                    font.pixelSize: 12
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.toggled()
                }
            }

            Rectangle {
                visible: root.dot
                anchors.centerIn: parent
                width: 8
                height: 8
                radius: 4
                color: Theme.accent
                antialiasing: true
            }
        }

        Text {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignVCenter
            text: root.label
            color: root.muted ? Theme.textMuted
                              : ((root.selected || (root.nodeKind !== "item" && root.nodeKind !== "placeholder"))
                                 ? Theme.textPrimary : Theme.textSecondary)
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontBody
            font.bold: root.selected
            elide: Text.ElideRight
        }

        Rectangle {
            visible: root.badge.length > 0
            Layout.preferredWidth: badgeLabel.implicitWidth + 10
            Layout.preferredHeight: 16
            radius: 3
            color: Theme.badgeBg

            Text {
                id: badgeLabel
                anchors.centerIn: parent
                text: root.badge
                color: Theme.textSecondary
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontTiny
            }
        }

        CloseIconButton {
            visible: root.nodeKind === "job"
            Layout.preferredWidth: 16
            Layout.preferredHeight: 16
            onClicked: root.closeRequested()
        }
    }
}
