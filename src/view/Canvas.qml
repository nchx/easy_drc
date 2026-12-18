import QtQuick
FilmLayer {
    id: board
    width: 960
    height: 680
    MouseArea {
        anchors.fill: parent
        property point last
        onPressed: mouse => last = Qt.point(mouse.x, mouse.y)
        onPositionChanged: mouse => {
            if (pressed) board.pan(mouse.x-last.x, mouse.y-last.y)
            last = Qt.point(mouse.x,mouse.y)
        }
        onWheel: wheel => {
            board.zoomCentered(Math.pow(1.2, wheel.angleDelta.y / 120));
            wheel.accepted = true;
        }
    }
}
