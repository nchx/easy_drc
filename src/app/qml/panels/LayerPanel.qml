import QtQuick
import QtQuick.Controls
import EasyDRC 1.0
import "../components"

// “图层”标签页：面包屑、全选/全不选/反选、图层清单。
Item {
    id: root
    required property ProjectSession session

    Item {
        id: breadcrumb
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: 30

        Text {
            anchors.fill: parent
            anchors.leftMargin: 14
            anchors.rightMargin: 14
            verticalAlignment: Text.AlignVCenter
            text: root.session.jobName + " / 2D · " + root.session.stepName
            color: Theme.textSecondary
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontBody
            elide: Text.ElideRight
        }
    }

    Rectangle {
        id: tools
        anchors.top: breadcrumb.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        height: 32
        color: Theme.panelBandBg

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            height: 1
            color: Theme.panelLine
            opacity: 0.7
        }

        Row {
            anchors.left: parent.left
            anchors.leftMargin: 14
            anchors.verticalCenter: parent.verticalCenter
            spacing: 0

            TextButton {
                width: 56
                height: 32
                text: "全选"
                fontPixelSize: Theme.fontSmall + 1
                textColor: Theme.textSecondary
                onClicked: root.session.showAllLayers()
            }
            TextButton {
                width: 56
                height: 32
                text: "全不选"
                fontPixelSize: Theme.fontSmall + 1
                textColor: Theme.textSecondary
                onClicked: root.session.hideAllLayers()
            }
            TextButton {
                width: 56
                height: 32
                text: "反选"
                fontPixelSize: Theme.fontSmall + 1
                textColor: Theme.textSecondary
                onClicked: root.session.invertLayers()
            }
        }
    }

    ListView {
        id: list
        anchors.top: tools.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        clip: true
        model: root.session.layers
        boundsBehavior: Flickable.StopAtBounds

        delegate: LayerRow {
            width: ListView.view.width
            layerName: model.name
            layerType: model.type
            layerVisible: model.visible
            active: model.active
            chipColor: model.color
            onVisibilityToggled: function(visible) {
                root.session.setLayerVisible(index, visible);
            }
            onActivated: root.session.activateLayer(index)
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
