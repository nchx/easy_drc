import QtQuick
import QtQuick.Controls
import EasyDRC 1.0

// 侧栏列表共用的紧凑滚动条。
ScrollBar {
    id: root

    property Flickable flickable

    width: 6
    policy: flickable && flickable.contentHeight > flickable.height
            ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
    background: Item {}
    contentItem: Rectangle {
        implicitWidth: 4
        radius: 2
        color: Theme.controlBorder
        opacity: root.pressed ? 0.95 : 0.6
    }
}
