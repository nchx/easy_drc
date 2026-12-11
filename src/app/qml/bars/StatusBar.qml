import QtQuick
import EasyDRC 1.0
import "../components"

// 底部状态栏：Step/修订/缩放、导入摘要与右侧单位入口。
Item {
    id: root
    required property ProjectSession session
    property real zoom: 0

    width: parent ? parent.width : 0
    height: Theme.statusBarHeight

    Rectangle {
        anchors.fill: parent
        color: Theme.chromeBg
    }

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: 1
        color: Theme.chromeLine
    }

    Row {
        anchors.left: parent.left
        anchors.leftMargin: 14
        anchors.verticalCenter: parent.verticalCenter
        height: Theme.statusBarHeight
        spacing: 7

        Text {
            height: Theme.statusBarHeight
            verticalAlignment: Text.AlignVCenter
            text: root.session.stepName
            color: Theme.statusText
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontSmall + 1
        }
        Text {
            height: Theme.statusBarHeight
            verticalAlignment: Text.AlignVCenter
            text: "·"
            color: Theme.textMuted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontSmall + 1
        }
        Text {
            height: Theme.statusBarHeight
            verticalAlignment: Text.AlignVCenter
            text: root.session.revisionLabel
            color: Theme.statusText
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontSmall + 1
        }
        Text {
            height: Theme.statusBarHeight
            verticalAlignment: Text.AlignVCenter
            text: "·"
            color: Theme.textMuted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontSmall + 1
        }
        Text {
            height: Theme.statusBarHeight
            verticalAlignment: Text.AlignVCenter
            text: Number(root.zoom).toFixed(2) + " px/mm"
            color: Theme.statusText
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontSmall + 1
        }

        Item {
            width: 8
        }

        Text {
            height: Theme.statusBarHeight
            verticalAlignment: Text.AlignVCenter
            text: root.session.statusSummary
            color: Theme.textSecondary
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontSmall + 1
        }
    }

    Row {
        anchors.right: parent.right
        anchors.rightMargin: 10
        anchors.verticalCenter: parent.verticalCenter
        height: Theme.statusBarHeight
        spacing: 14

        TextButton {
            height: Theme.statusBarHeight
            text: "日志"
            fontPixelSize: Theme.fontSmall + 1
            textColor: Theme.textMuted
            onClicked: {}
        }
        TextButton {
            height: Theme.statusBarHeight
            text: "Python"
            fontPixelSize: Theme.fontSmall + 1
            textColor: Theme.textMuted
            onClicked: {}
        }
        TextButton {
            height: Theme.statusBarHeight
            text: "环境"
            fontPixelSize: Theme.fontSmall + 1
            textColor: Theme.textMuted
            onClicked: {}
        }

        Item {
            width: 74
            height: Theme.statusBarHeight

            AppMenuButton {
                anchors.centerIn: parent
                outlined: true
                compact: true
                openUp: true
                alignRight: true
                popupWidth: 82
                text: root.session.unit
                items: [
                    { kind: "item", text: "mm", action: "mm" },
                    { kind: "item", text: "mil", action: "mil" },
                    { kind: "item", text: "inch", action: "inch" }
                ]
                onActionTriggered: function(action) {
                    root.session.unit = action;
                }
            }
        }
    }
}
