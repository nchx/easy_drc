import QtQuick
import EasyDRC 1.0

// 通用 QML 停靠面板。标题由面板内部的标签条表达，避免重复占用垂直空间。
Item {
    id: root

    property alias contentData: contentHost.data

    implicitWidth: Theme.dockWidth
    implicitHeight: 160
    clip: true

    Rectangle {
        anchors.fill: parent
        color: Theme.panelBg
    }

    Item {
        id: contentHost
        anchors.fill: parent
        clip: true
    }
}
