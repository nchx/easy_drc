import QtQuick
import EasyDRC 1.0

// 标签和树行共用的关闭按钮。
Item {
    id: root

    signal clicked()

    implicitWidth: 16
    implicitHeight: 16

    Text {
        anchors.centerIn: parent
        text: "×"
        color: pointer.containsMouse ? Theme.textPrimary : Theme.textMuted
        font.family: Theme.fontFamily
        font.pixelSize: 13
    }

    MouseArea {
        id: pointer
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: function(mouse) {
            mouse.accepted = true;
            root.clicked();
        }
    }
}
