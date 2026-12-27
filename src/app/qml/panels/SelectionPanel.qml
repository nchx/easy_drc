import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import EasyDRC 1.0
import "../components"
import "../features/cam"

ColumnLayout {
    id: panel
    required property ProjectSession session
    signal closeRequested()
    signal focusCanvas()
    readonly property int mask: session ? session.pickMask : 0
    spacing: 0

    component Caption: Text {
        color: Theme.textPrimary
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fontBody
        verticalAlignment: Text.AlignVCenter
    }
    component Band: Rectangle {
        Layout.fillWidth: true
        implicitHeight: Theme.dockTabHeight
        color: Theme.panelBandBg
        Rectangle {
            anchors.bottom: parent.bottom
            width: parent.width
            height: 1
            color: Theme.chromeLine
        }
    }

    Band {
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 12
            anchors.rightMargin: 8
            Caption { text: panel.session && panel.session.pickedCount > 1 ? "已选 " + panel.session.pickedCount + " 项" : "对象参数"; font.bold: true; Layout.fillWidth: true }
            TextButton {
                visible: properties.count > 0
                text: "清除"
                fontPixelSize: Theme.fontSmall
                onClicked: panel.session.clearPicked()
            }
            CloseIconButton {
                Layout.preferredWidth: 22
                Layout.preferredHeight: 24
                onClicked: panel.closeRequested()
            }
        }
    }

    ListView {
        id: properties
        objectName: "objectProperties"
        Layout.fillWidth: true
        Layout.fillHeight: true
        clip: true
        model: panel.session ? panel.session.objectProperties : []
        header: Item {
            width: properties.width
            height: panel.session && panel.session.hasPickedObject ? form.implicitHeight + 8 : 0
            CamPropertyEditor {
                id: form
                onFocusCanvas: panel.focusCanvas()
                x: 12
                width: parent.width - 24
                session: panel.session
            }
        }
        Connections {
            target: panel.session
            function onPickedChanged() { properties.positionViewAtBeginning(); }
        }
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: PanelScrollBar { flickable: properties }
        delegate: Rectangle {
            required property var modelData
            required property int index
            width: properties.width
            height: Math.max(29, value.implicitHeight + 10)
            color: index % 2 ? Theme.panelBandBg : Theme.panelBg
            Caption {
                x: 12
                height: parent.height
                text: modelData.key
                color: Theme.textSecondary
            }
            Caption {
                id: value
                x: 84
                width: parent.width - x - 12
                anchors.verticalCenter: parent.verticalCenter
                wrapMode: Text.WrapAnywhere
                textFormat: Text.PlainText
                text: modelData.value
                color: index === 0 ? Theme.accent : Theme.textPrimary
            }
        }

        Column {
            visible: properties.count === 0
            anchors.centerIn: parent
            spacing: 7
            Caption {
                anchors.horizontalCenter: parent.horizontalCenter
                text: panel.mask ? "未选中对象" : "已关闭所有类型"
                color: Theme.textSecondary
            }
            Caption {
                text: !panel.mask ? "请在下方勾选可选类型"
                      : (panel.mask & 15) === 15 ? "重叠时优先选择小图元"
                      : (panel.mask & 16) ? "点击走线或焊盘高亮网络" : "单击图形查看参数"
                color: Theme.textMuted
                font.pixelSize: Theme.fontSmall
            }
        }
    }

    Band {
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 12
            anchors.rightMargin: 8
            Caption { text: "选择过滤"; font.bold: true; Layout.fillWidth: true }
            TextButton {
                text: "全选"
                fontPixelSize: Theme.fontSmall
                onClicked: panel.session.pickMask = 31
            }
            TextButton {
                text: "全不选"
                fontPixelSize: Theme.fontSmall
                onClicked: panel.session.pickMask = 0
            }
        }
    }

    GridLayout {
        Layout.fillWidth: true
        Layout.margins: 8
        columns: 2
        rowSpacing: 3
        columnSpacing: 4
        Repeater {
            model: ["直线", "圆弧", "焊盘", "面域", "网络"]
            delegate: Rectangle {
                id: option
                required property int index
                required property string modelData
                readonly property int bit: 1 << index
                readonly property bool selected: (panel.mask & bit) !== 0
                objectName: "pickFilter" + index
                Layout.fillWidth: true
                Layout.columnSpan: bit === 16 ? 2 : 1
                implicitHeight: 32
                radius: Theme.radius
                color: mouse.containsMouse ? Theme.hoverBg : Theme.panelBg
                AppCheckBox {
                    x: 5
                    anchors.verticalCenter: parent.verticalCenter
                    checked: option.selected
                }
                Caption {
                    x: 32
                    height: parent.height
                    text: option.modelData
                    color: option.selected ? Theme.textPrimary : Theme.textMuted
                }
                Caption {
                    visible: option.bit === 16
                    anchors.right: parent.right
                    anchors.rightMargin: 6
                    height: parent.height
                    text: panel.mask === 31 ? "单选此项可选整网" : "跨可见图层"
                    font.pixelSize: Theme.fontSmall
                    color: Theme.textMuted
                }
                MouseArea {
                    id: mouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    // Enabling Net from the default four geometry types should
                    // enter net picking. The Select All button keeps mask 31.
                    onClicked: panel.session.pickMask = option.bit === 16 && panel.mask === 15
                               ? 16 : (panel.mask ^ option.bit)
                }
            }
        }
    }
}
