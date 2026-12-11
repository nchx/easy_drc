import QtQuick
import EasyDRC 1.0

// 图层清单的一行：显隐勾选、名称、色标、展开箭头。
// 数据从 LayerListModel 的角色注入，勾选/激活通过信号回到 Session。
Item {
    id: root
    property string layerName
    property string layerType
    property bool layerVisible: true
    property bool active: false
    property color chipColor: "#7a8ee0"
    signal visibilityToggled(bool visible)
    signal activated()

    implicitHeight: Theme.layerRowHeight
    height: Theme.layerRowHeight
    width: parent ? parent.width : 0

    Rectangle {
        anchors.fill: parent
        color: root.active ? Theme.selectedBg
                           : (pointer.containsMouse ? Theme.hoverBg : "transparent")
    }

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 1
        color: Theme.panelLine
        opacity: root.active ? 0 : 0.6
    }

    MouseArea {
        id: pointer
        anchors.fill: parent
        hoverEnabled: true
        onClicked: root.activated()
    }

    AppCheckBox {
        id: check
        x: 12
        anchors.verticalCenter: parent.verticalCenter
        checked: root.layerVisible
        onToggled: function(value) { root.visibilityToggled(value); }
    }

    Text {
        id: nameLabel
        anchors.left: check.right
        anchors.leftMargin: 9
        anchors.right: chip.left
        anchors.rightMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        text: root.layerName
        color: Theme.textPrimary
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fontBody
        elide: Text.ElideRight
    }

    Rectangle {
        id: chip
        width: 14
        height: 14
        radius: 3
        color: root.chipColor
        anchors.right: arrow.left
        anchors.rightMargin: 12
        anchors.verticalCenter: parent.verticalCenter
        opacity: root.layerVisible ? 1.0 : 0.35

        Rectangle {
            anchors.fill: parent
            radius: parent.radius
            color: "transparent"
            border.width: 1
            border.color: Qt.rgba(1, 1, 1, 0.16)
        }
    }

    Text {
        id: arrow
        anchors.right: parent.right
        anchors.rightMargin: 12
        anchors.verticalCenter: parent.verticalCenter
        text: "▸"
        color: arrowPointer.containsMouse ? Theme.textPrimary : Theme.textMuted
        font.family: Theme.fontFamily
        font.pixelSize: 11
    }

    MouseArea {
        id: arrowPointer
        anchors.fill: arrow
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: root.activated()
    }
}
