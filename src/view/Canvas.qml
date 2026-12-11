import QtQuick
import EasyDRC 1.0
BoardLayer {
    id: board
    width: 960
    height: 680
    layer.enabled: true
    layer.effect: ShaderEffect {
        property var source
        property real negative: board.negativeFilm ? 1 : 0
        fragmentShader: "qrc:/pcb/shaders/film.frag.qsb"
    }
    MouseArea {
        anchors.fill: parent
        property point last
        onPressed: mouse => last = Qt.point(mouse.x, mouse.y)
        onPositionChanged: mouse => {
            if (pressed) board.pan(mouse.x-last.x, mouse.y-last.y)
            last = Qt.point(mouse.x,mouse.y)
        }
        onWheel: wheel => board.zoomAt(wheel.x, wheel.y, Math.pow(1.2, wheel.angleDelta.y/120))
    }
}
