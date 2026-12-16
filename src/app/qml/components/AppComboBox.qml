import QtQuick
import QtQuick.Controls
import EasyDRC 1.0

// 应用统一的下拉框：深色弹层、细边框和紧凑行高，避免平台默认浅色弹层。
ComboBox {
    id: control

    readonly property color popupBackground: Theme.panelBg
    readonly property color popupBorder: Theme.controlBorder
    readonly property int popupRadius: Theme.radius

    implicitHeight: 28
    font.family: Theme.fontFamily
    font.pixelSize: Theme.fontSmall
    spacing: 6

    palette.window: Theme.panelBg
    palette.windowText: Theme.textPrimary
    palette.base: Theme.panelBg
    palette.text: Theme.textPrimary
    palette.button: Theme.fieldBg
    palette.buttonText: Theme.textPrimary
    palette.highlight: Theme.selectedBg
    palette.highlightedText: Theme.textPrimary
    palette.light: Theme.selectedBg
    palette.midlight: Theme.hoverBg
    palette.mid: Theme.controlBorder
    palette.dark: Theme.chromeLine

    contentItem: Text {
        leftPadding: 9
        rightPadding: 24
        text: control.displayText
        color: control.enabled ? Theme.textPrimary : Theme.textMuted
        font: control.font
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }

    indicator: Text {
        x: control.width - width - 8
        y: (control.height - height) / 2
        text: "▾"
        color: control.enabled ? Theme.textSecondary : Theme.textMuted
        font.family: Theme.fontFamily
        font.pixelSize: 10
    }

    delegate: ItemDelegate {
        id: option
        required property int index
        required property var model
        required property var modelData

        width: ListView.view ? ListView.view.width : control.width
        implicitHeight: 30
        highlighted: control.highlightedIndex === index
        hoverEnabled: true

        contentItem: Text {
            leftPadding: 9
            rightPadding: 9
            text: control.textRole
                  ? String(option.model[control.textRole] ?? "")
                  : String(modelData ?? "")
            color: Theme.textPrimary
            font: control.font
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }

        background: Rectangle {
            color: control.currentIndex === option.index
                   ? Theme.selectedBg
                   : (option.highlighted || option.hovered ? Theme.hoverBg : "transparent")
        }

    }

    background: Rectangle {
        implicitHeight: 28
        radius: Theme.radius
        color: control.enabled && control.hovered ? Theme.hoverBg : Theme.fieldBg
        border.width: 1
        border.color: control.visualFocus ? Theme.accentBorder
                                         : (control.enabled ? Theme.controlBorder : Theme.panelLine)
    }

    popup: Popup {
        y: control.height + 2
        width: Math.max(control.width, 120)
        height: Math.min(contentItem.implicitHeight, 320)
        padding: 0
        palette: control.palette

        contentItem: Item {
            implicitHeight: list.contentHeight + 2

            ListView {
                id: list
                anchors.fill: parent
                anchors.margins: 1
                clip: true
                model: control.delegateModel
                currentIndex: control.highlightedIndex
                highlightMoveDuration: 0

                ScrollIndicator.vertical: ScrollIndicator {}
            }
        }

        background: Rectangle {
            color: control.popupBackground
            border.color: control.popupBorder
            border.width: 1
            radius: control.popupRadius
        }
    }
}
