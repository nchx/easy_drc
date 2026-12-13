import QtQuick
import EasyDRC 1.0

BoardLayer {
    id: board
    property color filmColor: Qt.rgba(0.91, 0.66, 0.29, 1)

    layer.enabled: true
    layer.effect: ShaderEffect {
        property var source
        property real negative: board.negativeFilm ? 1 : 0
        property color filmColor: board.filmColor
        fragmentShader: "qrc:/pcb/shaders/film.frag.qsb"
    }
}
