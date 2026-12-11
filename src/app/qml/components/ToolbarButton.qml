import QtQuick
import EasyDRC 1.0

// 画布右上角的模式按钮（顶视/参考板框/测量/适配/联动）。
Item {
    id: root
    property string text
    property bool checked: false
    property bool checkable: false
    signal clicked()
    signal toggled(bool checked)

    implicitWidth: label.implicitWidth + 20
    implicitHeight: 30
    width: implicitWidth
    height: implicitHeight

    Rectangle {
        anchors.fill: parent
        radius: 3
        color: root.checked ? Theme.selectedBg
                            : (pointer.containsMouse ? Theme.hoverBg : Theme.fieldBg)
        antialiasing: true
    }

    Text {
        id: label
        anchors.centerIn: parent
        text: root.text
        color: root.checked ? Theme.textPrimary : Theme.textSecondary
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fontBody
    }

    MouseArea {
        id: pointer
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: {
            if (root.checkable)
                root.toggled(!root.checked);
            root.clicked();
        }
    }
}
