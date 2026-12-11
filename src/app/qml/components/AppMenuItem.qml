import QtQuick
import EasyDRC 1.0

// 菜单的一行。item 结构：{ kind: "item"|"check"|"separator", text, action,
// checkable, checked, shortcut }；动作语义由打开的按钮解释。
Item {
    id: root
    property var item: null
    signal activated(string action, bool checked)

    readonly property bool isSeparator: item && item.kind === "separator"
    readonly property bool checkable: item && item.checkable === true
    readonly property bool checked: item && item.checked === true

    implicitHeight: isSeparator ? 9 : 30
    implicitWidth: 200
    height: implicitHeight

    Rectangle {
        visible: root.isSeparator
        anchors.verticalCenter: parent.verticalCenter
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: 8
        anchors.rightMargin: 8
        height: 1
        color: Theme.menuSeparator
    }

    Rectangle {
        id: row
        visible: !root.isSeparator
        anchors.fill: parent
        radius: 3
        color: pointer.containsMouse ? Theme.hoverBg : "transparent"

        Text {
            visible: root.checkable
            anchors.left: parent.left
            anchors.leftMargin: 10
            anchors.verticalCenter: parent.verticalCenter
            text: "✓"
            color: Theme.accent
            font.family: Theme.fontFamily
            font.pixelSize: 12
            font.bold: true
            opacity: root.checked ? 1 : 0
        }

        Text {
            anchors.left: parent.left
            anchors.leftMargin: root.checkable ? 31 : 12
            anchors.right: shortcut.left
            anchors.rightMargin: 10
            anchors.verticalCenter: parent.verticalCenter
            text: root.item && root.item.text ? root.item.text : ""
            color: Theme.textPrimary
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontBody
            elide: Text.ElideRight
        }

        Text {
            id: shortcut
            anchors.right: parent.right
            anchors.rightMargin: 10
            anchors.verticalCenter: parent.verticalCenter
            text: root.item && root.item.shortcut ? root.item.shortcut : ""
            color: Theme.textMuted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontSmall
        }

        MouseArea {
            id: pointer
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: root.activated(root.item.action, !root.checked)
        }
    }
}
