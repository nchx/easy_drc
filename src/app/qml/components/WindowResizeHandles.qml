import QtQuick
import EasyDRC 1.0

// 无边框窗口的 8 向缩放热区。拖动交给平台窗口系统（startSystemResize），
// 因而贴边/多屏 DPI 与原生窗口一致。
Item {
    id: root

    readonly property int edge: 5
    readonly property bool maximized: Window.window
                                        && Window.window.visibility === Window.Maximized

    enabled: !maximized

    MouseArea {
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: root.edge
        cursorShape: Qt.SizeHorCursor
        onPressed: WindowHelper.startResize(Window.window, Qt.LeftEdge)
    }
    MouseArea {
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: root.edge
        cursorShape: Qt.SizeHorCursor
        onPressed: WindowHelper.startResize(Window.window, Qt.RightEdge)
    }
    MouseArea {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: root.edge
        cursorShape: Qt.SizeVerCursor
        onPressed: WindowHelper.startResize(Window.window, Qt.TopEdge)
    }
    MouseArea {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: root.edge
        cursorShape: Qt.SizeVerCursor
        onPressed: WindowHelper.startResize(Window.window, Qt.BottomEdge)
    }

    MouseArea {
        anchors.left: parent.left
        anchors.top: parent.top
        width: root.edge + 4
        height: root.edge + 4
        cursorShape: Qt.SizeFDiagCursor
        onPressed: WindowHelper.startResize(Window.window, Qt.LeftEdge | Qt.TopEdge)
    }
    MouseArea {
        anchors.right: parent.right
        anchors.top: parent.top
        width: root.edge + 4
        height: root.edge + 4
        cursorShape: Qt.SizeBDiagCursor
        onPressed: WindowHelper.startResize(Window.window, Qt.RightEdge | Qt.TopEdge)
    }
    MouseArea {
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        width: root.edge + 4
        height: root.edge + 4
        cursorShape: Qt.SizeBDiagCursor
        onPressed: WindowHelper.startResize(Window.window, Qt.LeftEdge | Qt.BottomEdge)
    }
    MouseArea {
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        width: root.edge + 4
        height: root.edge + 4
        cursorShape: Qt.SizeFDiagCursor
        onPressed: WindowHelper.startResize(Window.window, Qt.RightEdge | Qt.BottomEdge)
    }
}
