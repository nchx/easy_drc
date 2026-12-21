import QtQuick
import EasyDRC 1.0
import "qrc:/pcb" as Pcb
import "../components"

// 画布区域：渲染项 + 顶视/参考板框/测量/适配/联动工具条。
// 视图操作（适配）通过 Session，拖动/缩放仍留在渲染项上。
Item {
    id: view
    required property ProjectSession session
    clip: true
    signal activated()

    readonly property alias board: boardItem
    property bool showBoardFrame: false
    property bool measureMode: false
    property bool viewActive: false
    property int focusRequest: 0
    property ProjectSession attachedSession: null
    property bool viewReady: false
    property bool autoFitOnResize: false
    property bool followingFit: autoFitOnResize
    focus: viewActive
    property int measurePoints: 0
    property point measureStart
    property point measureEnd
    readonly property var cameraState: [boardItem.center, boardItem.zoom, boardItem.mirrored,
                                        boardItem.width, boardItem.height]

    function screenAt(point) {
        // The camera conversion is exposed as a method, so track its inputs here.
        return cameraState ? boardItem.screenAt(point) : Qt.point(0, 0);
    }

    function measureAt(pixel) {
        const point = boardItem.worldAt(pixel);
        if (measurePoints === 1) {
            measureEnd = point;
            measurePoints = 2;
        } else {
            measureStart = point;
            measureEnd = point;
            measurePoints = 1;
        }
    }

    function cancelMeasurement() {
        measurePoints = 0;
    }

    function fitToBoard() {
        followingFit = autoFitOnResize;
        session.fitView();
    }

    onMeasureModeChanged: cancelMeasurement()
    onViewActiveChanged: {
        if (viewActive)
            forceActiveFocus();
    }
    onFocusRequestChanged: {
        if (viewActive)
            forceActiveFocus();
    }
    Keys.onEscapePressed: { cancelMeasurement(); session.clearMarker(); session.clearPicked() }
    Connections {
        target: view.session
        function onStepChanged() { view.cancelMeasurement(); }
        function onMarkerChanged() {
            if (view.session.marker.a !== undefined)
                view.followingFit = false
        }
        function onLinkedChanged() { stopFittingToShowSelection(); }
        function onSelectionChanged() { stopFittingToShowSelection(); }

        function stopFittingToShowSelection() {
            if (view.session.linked && view.session.selectionPoints.length > 0)
                view.followingFit = false;
        }
    }

    function restoreWhenReady() {
        if (viewReady || !attachedSession || boardItem.width < 50 || boardItem.height < 50)
            return;
        viewReady = true;
        attachedSession.restoreView();
    }

    function attachSession() {
        if (attachedSession)
            attachedSession.attachCanvas(null);
        attachedSession = session;
        cancelMeasurement();
        viewReady = false;
        attachedSession.attachCanvas(boardItem);
        restoreWhenReady();
    }

    function canvasResized() {
        if (viewReady && followingFit)
            session.fitView();
        else
            restoreWhenReady();
    }

    Component.onCompleted: attachSession()
    Component.onDestruction: {
        if (attachedSession)
            attachedSession.attachCanvas(null);
    }
    onSessionChanged: {
        if (attachedSession)
            attachSession();
    }
    BoardLayer {
        id: boardItem
        objectName: "boardCamera"
        anchors.fill: parent
        onWidthChanged: view.canvasResized()
        onHeightChanged: view.canvasResized()

        Repeater {
            model: view.session.layers

            delegate: Loader {
                id: layerLoader
                anchors.fill: parent
                active: model.visible
                z: boardItem.mirrored ? index : -index
                readonly property string layerKey: model.key
                readonly property color layerColor: model.color

                sourceComponent: Pcb.FilmLayer {
                    id: renderLayer
                    center: boardItem.center
                    zoom: boardItem.zoom
                    mirrored: boardItem.mirrored
                    filmColor: layerLoader.layerColor
                    Component.onCompleted: view.session.bindLayer(renderLayer, layerLoader.layerKey)
                }
            }
        }
    }

    Loader {
        id: highlight
        anchors.fill: parent
        active: view.session.hasPickedObject
        sourceComponent: Pcb.FilmLayer {
            id: overlay
            objectName: "selectionHighlight"
            center: boardItem.center
            zoom: boardItem.zoom
            mirrored: boardItem.mirrored
            filmColor: "white"
            readonly property ProjectSession ownerSession: view.session
            onOwnerSessionChanged: if (ownerSession) ownerSession.updateHighlight(overlay)
            Component.onCompleted: view.session.updateHighlight(overlay)
            Connections {
                target: view.session
                function onPickedChanged() { view.session.updateHighlight(overlay); }
            }
        }
    }

    // 参考板框：由 Step 的板框包络换算到当前相机，可在任意缩放下框住板面。
    Rectangle {
        id: boardFrame
        objectName: "boardFrame"
        readonly property var bounds: view.session.boardBoundsMm
        visible: view.showBoardFrame && bounds.width > 0 && bounds.height > 0
        readonly property var screenRect: {
            const a = view.screenAt(Qt.point(bounds.x, bounds.y));
            const b = view.screenAt(Qt.point(bounds.x + bounds.width, bounds.y + bounds.height));
            return Qt.rect(Math.min(a.x, b.x), Math.min(a.y, b.y), Math.abs(b.x - a.x), Math.abs(b.y - a.y));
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

    Repeater {
        model: view.session.linked ? view.session.selectionPoints : []
        delegate: Rectangle {
            required property point modelData
            readonly property point pixel: view.screenAt(modelData)
            x: pixel.x - width / 2
            y: pixel.y - height / 2
            width: 14
            height: width
            radius: width / 2
            color: "transparent"
            border.color: Theme.accent
            border.width: 2
        }
    }

    Item {
        id: measurement
        anchors.fill: parent
        visible: view.measureMode && view.measurePoints > 0
        readonly property point start: view.screenAt(view.measureStart)
        readonly property point end: view.screenAt(view.measureEnd)
        readonly property real deltaX: end.x - start.x
        readonly property real deltaY: end.y - start.y

        Rectangle {
            x: measurement.start.x
            y: measurement.start.y
            width: Math.hypot(measurement.deltaX, measurement.deltaY)
            height: 2
            color: Theme.accent
            transformOrigin: Item.Left
            rotation: Math.atan2(measurement.deltaY, measurement.deltaX) * 180 / Math.PI
        }

        Repeater {
            model: [measurement.start, measurement.end]
            delegate: Rectangle {
                required property point modelData
                x: modelData.x - width / 2
                y: modelData.y - height / 2
                width: 7
                height: width
                radius: width / 2
                color: Theme.accent
            }
        }

        Rectangle {
            x: Math.max(4, Math.min(parent.width - width - 4, (measurement.start.x + measurement.end.x) / 2 + 8))
            y: Math.max(4, Math.min(parent.height - height - 4, (measurement.start.y + measurement.end.y) / 2 + 8))
            width: distanceLabel.implicitWidth + 16
            height: distanceLabel.implicitHeight + 8
            radius: 4
            color: Theme.fieldBg
            border.color: Theme.accentBorder

            Text {
                id: distanceLabel
                objectName: "measurementDistance"
                anchors.centerIn: parent
                text: {
                    const canvasLength = Math.hypot(view.measureEnd.x - view.measureStart.x,
                                                    view.measureEnd.y - view.measureStart.y);
                    const unit = view.session.unit;
                    return view.session.canvasLengthToDisplay(canvasLength).toFixed(unit === "inch" ? 4 : 3) + " " + unit;
                }
                color: Theme.textPrimary
                font.pixelSize: Theme.fontBody
            }
        }
    }

    MouseArea {
        id: input
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton | Qt.MiddleButton | Qt.RightButton
        hoverEnabled: view.measureMode
        cursorShape: view.measureMode ? Qt.CrossCursor : Qt.ArrowCursor
        property point pressPoint
        property bool dragging: false
        property point last
        onPressed: function(mouse) {
            view.activated();
            view.forceActiveFocus();
            pressPoint = last = Qt.point(mouse.x, mouse.y);
            dragging = false;
        }
        onPositionChanged: function(mouse) {
            if ((pressedButtons & Qt.MiddleButton) || (!view.measureMode && (pressedButtons & Qt.LeftButton))) {
                if (!dragging && !(pressedButtons & Qt.MiddleButton)
                        && Math.hypot(mouse.x - pressPoint.x, mouse.y - pressPoint.y) < 4)
                    return;
                dragging = true;
                view.followingFit = false;
                boardItem.pan(mouse.x - last.x, mouse.y - last.y);
            } else if (view.measureMode && view.measurePoints === 1) {
                view.measureEnd = boardItem.worldAt(Qt.point(mouse.x, mouse.y));
            }
            last = Qt.point(mouse.x, mouse.y);
        }
        onClicked: function(mouse) {
            if (dragging) return;
            if (!view.measureMode) {
                if (mouse.button === Qt.LeftButton)
                    view.session.pickObject(boardItem.worldAt(Qt.point(mouse.x, mouse.y)),
                                            boardItem.zoom, boardItem.mirrored);
                return;
            }
            if (mouse.button === Qt.LeftButton)
                view.measureAt(Qt.point(mouse.x, mouse.y));
            else if (mouse.button === Qt.RightButton)
                view.cancelMeasurement();
        }
        onWheel: function(wheel) {
            view.activated();
            view.followingFit = false;
            boardItem.zoomCentered(Math.pow(1.2, wheel.angleDelta.y / 120));
            wheel.accepted = true;
        }
        onDoubleClicked: function(mouse) {
            if (!view.measureMode && mouse.button === Qt.LeftButton)
                view.fitToBoard();
            else
                mouse.accepted = false;
        }
    }

    Text {
        objectName: "viewCaption"
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.topMargin: 12
        anchors.leftMargin: 12
        width: Math.max(0, Math.min(implicitWidth, view.width * 0.46))
        text: view.session.hasProject
              ? view.session.jobName + " · 2D · " + view.session.stepName
                + " · " + view.session.revisionLabel
              : ""
        color: view.viewActive ? Theme.textSecondary : Theme.textMuted
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fontSmall
        elide: Text.ElideRight
        z: 4
    }

    Item {
        id: issue
        anchors.fill: parent
        readonly property var dataPoint: view.session.marker
        visible: dataPoint.a !== undefined
        readonly property point start: visible ? view.screenAt(dataPoint.a) : Qt.point(0,0)
        readonly property point end: visible ? view.screenAt(dataPoint.b) : start
        Repeater {
            model: issue.visible ? issue.dataPoint.lines : []
            Rectangle {
                required property var modelData
                readonly property point a: view.screenAt(modelData.a)
                readonly property point b: view.screenAt(modelData.b)
                x: a.x
                y: a.y - 2
                height: 4
                width: Math.hypot(b.x-a.x, b.y-a.y)
                transformOrigin: Item.Left
                rotation: Math.atan2(b.y-a.y,b.x-a.x)*180/Math.PI
                color: Theme.markerLine
                antialiasing: true
            }
        }
        Rectangle {
            x: issue.start.x
            y: issue.start.y - 1
            width: Math.hypot(issue.end.x-issue.start.x, issue.end.y-issue.start.y)
            height: 2
            transformOrigin: Item.Left
            rotation: Math.atan2(issue.end.y-issue.start.y,issue.end.x-issue.start.x)*180/Math.PI
            color: Theme.markerText
            antialiasing: true
        }
        Repeater {
            model: [issue.start, issue.end]
            Rectangle {
                required property point modelData
                width: 10; height: 10; radius: 5
                x: modelData.x-5; y: modelData.y-5
                color: Theme.markerText; border.color: Theme.markerLabelBorder
            }
        }
        Rectangle {
            x: Math.max(4, Math.min(parent.width - width - 4,
                                    (issue.start.x + issue.end.x - width) / 2))
            y: Math.max(4, Math.min(parent.height - height - 4,
                                    (issue.start.y + issue.end.y) / 2 - height - 14))
            color: Theme.markerLabelBg; radius: 4
            width: caption.implicitWidth+16; height: caption.implicitHeight+10
            Text {
                id: caption
                anchors.centerIn: parent
                color: Theme.markerText
                text: !issue.visible ? "" : issue.dataPoint.limit_dbu === 0 && issue.dataPoint.kind
                    ? issue.dataPoint.kind : (issue.dataPoint.kind !== undefined
                    ? issue.dataPoint.kind + " · " : "")
                    + issue.dataPoint.value.toFixed(4)
                    + " " + view.session.unit + "  Δ "
                    + (issue.dataPoint.value-issue.dataPoint.limit).toFixed(4)
            }
        }
    }
    Flow {
        id: toolbar
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.topMargin: 12
        anchors.leftMargin: 8
        anchors.rightMargin: 14
        layoutDirection: Qt.RightToLeft
        spacing: 5
        visible: view.session.hasProject

        ToolbarButton {
            objectName: "linkButton"
            text: "联动"
            checkable: true
            checked: view.session.linked
            onToggled: function(value) {
                view.activated();
                view.session.linked = value;
            }
        }
        ToolbarButton {
            objectName: "fitButton"
            text: "适配"
            onClicked: {
                view.activated();
                view.fitToBoard();
            }
        }
        ToolbarButton {
            objectName: "measureButton"
            text: "测量"
            checkable: true
            checked: view.measureMode
            onToggled: function(value) {
                view.activated();
                view.measureMode = value;
            }
        }
        ToolbarButton {
            objectName: "clearDfmMarker"
            text: "清除标记"
            visible: view.session.hasMarker
            onClicked: {
                view.activated();
                view.session.clearMarker();
            }
        }
        ToolbarButton {
            objectName: "boardFrameButton"
            text: "参考板框"
            checkable: true
            checked: view.showBoardFrame
            onToggled: function(value) {
                view.activated();
                view.showBoardFrame = value;
            }
        }
        ToolbarButton {
            objectName: "orientationButton"
            text: boardItem.mirrored ? "底视" : "顶视"
            checked: boardItem.mirrored
            onClicked: {
                view.activated();
                boardItem.mirrored = !boardItem.mirrored;
            }
        }
    }
}
