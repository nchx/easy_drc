import QtQuick
import QtQuick.Controls
import EasyDRC 1.0
import "../components"
import "../shell"

// “图层”标签页：批量显隐和单层开关。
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
            text: root.session.jobName + " / " + root.session.stepName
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
                width: 42
                height: 32
                text: "全显"
                fontPixelSize: Theme.fontSmall + 1
                textColor: Theme.textSecondary
                onClicked: root.session.showAllLayers()
            }
            TextButton {
                width: 42
                height: 32
                text: "全隐"
                fontPixelSize: Theme.fontSmall + 1
                textColor: Theme.textSecondary
                onClicked: root.session.hideAllLayers()
            }
            TextButton {
                width: 36
                height: 32
                text: "反选"
                fontPixelSize: Theme.fontSmall + 1
                textColor: Theme.textSecondary
                onClicked: root.session.invertLayers()
            }
            TextButton { width: 48; height: 32; text: "全参与"; fontPixelSize: 12; onClicked: root.session.affectAllLayers(true) }
            TextButton { width: 48; height: 32; text: "清参与"; fontPixelSize: 12; onClicked: root.session.affectAllLayers(false) }
        }
    }

    Row {
        id: headings
        anchors.top: tools.bottom
        x: 8
        height: 24
        Repeater {
            model: ["显示", "参与", "层名 · 单击设为工作层"]
            Text {
                required property int index
                required property string modelData
                width: index === 2 ? 150 : 37
                height: 24
                color: Theme.textMuted
                text: modelData
                font.pixelSize: Theme.fontSmall
                verticalAlignment: Text.AlignVCenter
            }
        }
    }
    AppMenu {
        id: layerMenu
        property int row: -1
        property bool editable: false
        property bool participating: false
        property bool shown: false
        MenuItem { text: "设为工作层"; onTriggered: root.session.activateLayer(layerMenu.row) }
        MenuItem { text: "仅显示此层"; onTriggered: root.session.isolateLayer(layerMenu.row) }
        MenuItem { text: layerMenu.shown ? "隐藏" : "显示"; onTriggered: root.session.setLayerVisible(layerMenu.row, !layerMenu.shown) }
        MenuItem {
            text: layerMenu.participating ? "取消参与" : "参与编辑"
            enabled: layerMenu.editable
            onTriggered: root.session.affectLayer(layerMenu.row, !layerMenu.participating)
        }
    }
    ListView {
        id: list
        anchors.top: headings.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        clip: true
        model: root.session.layers
        boundsBehavior: Flickable.StopAtBounds

        delegate: LayerRow {
            width: ListView.view.width
            layerName: model.name
            layerVisible: model.visible
            active: model.active
            affected: model.affected
            artwork: model.artwork
            onAffectedToggled: value => root.session.affectLayer(index, value)
            chipColor: model.color
            onVisibilityToggled: function(visible) {
                root.session.setLayerVisible(index, visible);
            }
            onActivated: root.session.activateLayer(index)
            onIsolated: root.session.isolateLayer(index)
            onMenuRequested: {
                layerMenu.row = index;
                layerMenu.editable = artwork && !active;
                layerMenu.participating = affected;
                layerMenu.shown = layerVisible;
                layerMenu.popup();
            }
        }

        ScrollBar.vertical: PanelScrollBar { flickable: list }
    }
}
