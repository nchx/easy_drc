import QtQuick
import EasyDRC 1.0
import "../components"

// 画布区域：渲染项 + 顶视/参考板框/测量/适配/联动工具条。
// 视图操作（适配）通过 Session，拖动/缩放仍留在渲染项上。
Item {
    id: view
    required property ProjectSession session

    readonly property alias board: boardItem
    readonly property real zoom: boardItem.zoom
    property bool showBoardFrame: false
    property bool measureMode: false
    property bool linkMode: true
    property bool initialFitDone: false

    function fitWhenReady() {
        if (initialFitDone || !view.session.canvasAttached || width < 50 || height < 50)
            return;
        initialFitDone = true;
        view.session.fitView();
    }

    Component.onCompleted: fitWhenReady()
    onWidthChanged: fitWhenReady()
    onHeightChanged: fitWhenReady()

    Connections {
        target: view.session
        function onCanvasAttachedChanged() { view.fitWhenReady(); }
    }

    BoardLayer {
        id: boardItem
        anchors.fill: parent
        visible: view.session.activeLayerVisible
        layer.enabled: true
        layer.effect: ShaderEffect {
            property var source
            property real negative: boardItem.negativeFilm ? 1 : 0
            fragmentShader: "qrc:/pcb/shaders/film.frag.qsb"
        }
    }

    // 参考板框：由 Step 的板框包络换算到当前相机，可在任意缩放下框住板面。
    Rectangle {
        id: boardFrame
        visible: view.showBoardFrame && view.session.activeLayerVisible
        readonly property var bounds: view.session.boardBoundsMm
        readonly property var screenRect: {
            if (!bounds || bounds.width <= 0 || bounds.height <= 0)
                return Qt.rect(0, 0, 0, 0);
            const scale = boardItem.zoom;
            return Qt.rect(view.width / 2 + (bounds.x - boardItem.center.x) * scale,
                           view.height / 2 - (bounds.y + bounds.height - boardItem.center.y) * scale,
                           bounds.width * scale,
                           bounds.height * scale);
        }
        x: screenRect.x
        y: screenRect.y
        width: screenRect.width
        height: screenRect.height
        color: "transparent"
        border.width: 1
        border.color: Theme.accentBorder
        antialiasing: true
    }

    MouseArea {
        id: input
        anchors.fill: parent
        property point last
        onPressed: function(mouse) { last = Qt.point(mouse.x, mouse.y); }
        onPositionChanged: function(mouse) {
            if (pressed)
                boardItem.pan(mouse.x - last.x, mouse.y - last.y);
            last = Qt.point(mouse.x, mouse.y);
        }
        onWheel: function(wheel) {
            boardItem.zoomAt(wheel.x, wheel.y, Math.pow(1.2, wheel.angleDelta.y / 120));
        }
        onDoubleClicked: view.session.fitView()
    }

    Row {
        id: toolbar
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.topMargin: 12
        anchors.rightMargin: 14
        spacing: 8

        ToolbarButton {
            text: "顶视"
            checked: true
        }
        ToolbarButton {
            text: "参考板框"
            checkable: true
            checked: view.showBoardFrame
            onToggled: function(value) { view.showBoardFrame = value; }
        }
        ToolbarButton {
            text: "测量"
            checkable: true
            checked: view.measureMode
            onToggled: function(value) { view.measureMode = value; }
        }
        ToolbarButton {
            text: "适配"
            onClicked: view.session.fitView()
        }
        ToolbarButton {
            text: "联动"
            checkable: true
            checked: view.linkMode
            onToggled: function(value) { view.linkMode = value; }
        }
    }
}
