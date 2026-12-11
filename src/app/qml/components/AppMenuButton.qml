import QtQuick
import QtQuick.Controls
import EasyDRC 1.0

// 统一的下拉菜单按钮：
//   - 标题栏的 文件/视图/帮助、规则组选择、状态栏单位都用它；
//   - items 是声明式数据，视图不关心具体业务动作；
//   - outlined 变体用于规则组/单位这类字段型下拉。
Item {
    id: root
    property string text
    property var items: []
    property bool outlined: false
    property bool openUp: false
    property bool alignRight: false
    property bool compact: false
    property bool bold: false
    property int labelWidth: 0
    property int popupWidth: Theme.menuWidth
    signal actionTriggered(string action, bool checked)

    function openMenu() { menu.open(); }
    function closeMenu() { menu.close(); }

    implicitWidth: content.implicitWidth + (outlined ? 22 : 18)
    implicitHeight: outlined ? (compact ? 24 : 28) : 28
    width: implicitWidth
    height: implicitHeight

    Rectangle {
        anchors.fill: parent
        radius: 3
        color: root.outlined ? Theme.fieldBg
                             : (pointer.containsMouse || menu.opened ? Theme.hoverBg : "transparent")
        border.width: root.outlined ? 1 : 0
        border.color: Theme.controlBorder
        antialiasing: true
    }

    Row {
        id: content
        anchors.centerIn: parent
        spacing: 5

        Text {
            anchors.verticalCenter: parent.verticalCenter
            width: root.labelWidth > 0 ? root.labelWidth : implicitWidth
            text: root.text
            color: root.outlined || root.compact ? Theme.textSecondary : Theme.textPrimary
            font.family: Theme.fontFamily
            font.pixelSize: root.compact ? Theme.fontSmall : Theme.fontBody
            font.bold: root.bold
            elide: Text.ElideRight
        }

        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: "▾"
            color: root.outlined || root.compact ? Theme.textMuted : Theme.textSecondary
            font.family: Theme.fontFamily
            font.pixelSize: 8
        }
    }

    MouseArea {
        id: pointer
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: menu.opened ? menu.close() : menu.open()
    }

    Popup {
        id: menu
        width: root.popupWidth
        x: root.alignRight ? root.width - width : 0
        y: root.openUp ? -height - 4 : root.height + 4
        padding: 6
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        enter: null
        exit: null

        background: Rectangle {
            color: Theme.fieldBg
            radius: 6
            border.width: 1
            border.color: Theme.controlBorder
        }

        contentItem: Column {
            spacing: 2
            Repeater {
                model: root.items
                delegate: AppMenuItem {
                    width: menu.width - 12
                    item: modelData
                    onActivated: function(action, checked) {
                        menu.close();
                        root.actionTriggered(action, checked);
                    }
                }
            }
        }
    }
}
