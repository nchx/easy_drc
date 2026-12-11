import QtQuick
import QtQuick.Window
import QtQuick.Controls
import EasyDRC 1.0
import "bars"
import "panels"
import "components"

// 应用外壳：无边框窗口 + 标题栏 + 左侧停靠栏 + 画布 + 状态栏。
// 所有业务状态来自 ProjectSession，QML 不持有文档指针。
Window {
    id: root
    required property ProjectSession session

    visible: true
    width: 1600
    height: 930
    minimumWidth: 1120
    minimumHeight: 700
    flags: Qt.Window | Qt.FramelessWindowHint
    color: Theme.windowBg
    title: root.session.documentTitle

    TitleBar {
        id: titleBar
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        session: root.session
        onAboutRequested: aboutPopup.open()
    }

    Item {
        id: body
        anchors.top: titleBar.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: statusBar.top

        LeftDock {
            id: dock
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.bottom: parent.bottom
            visible: root.session.leftDockVisible
            session: root.session
        }

        CanvasView {
            id: canvasView
            anchors.top: parent.top
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.left: dock.visible ? dock.right : parent.left
            session: root.session
        }
    }

    StatusBar {
        id: statusBar
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        session: root.session
        zoom: canvasView.zoom
    }

    WindowResizeHandles {
        anchors.fill: parent
        z: 1000
    }

    Popup {
        id: aboutPopup
        width: 360
        height: 170
        x: (root.width - width) / 2
        y: (root.height - height) / 2
        modal: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        padding: 0

        background: Rectangle {
            color: Theme.fieldBg
            radius: 8
            border.width: 1
            border.color: Theme.controlBorder
        }

        contentItem: Item {
            Column {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 22
                spacing: 8

                Text {
                    text: "EasyDRC"
                    color: Theme.textPrimary
                    font.family: Theme.fontFamily
                    font.pixelSize: 18
                    font.bold: true
                }
                Text {
                    text: "ODB++ 查看器 · Qt Quick 壳层"
                    color: Theme.textSecondary
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fontBody
                }
                Text {
                    text: "工程 / 图层侧栏、菜单与状态栏为界面复刻；\n文件动作暂未接入执行实现。"
                    color: Theme.textMuted
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fontSmall + 1
                    lineHeight: 1.3
                }
            }

            Rectangle {
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.rightMargin: 18
                anchors.bottomMargin: 14
                width: 64
                height: 26
                radius: 4
                color: closeAboutPointer.containsMouse ? Theme.hoverBg : "transparent"
                border.width: 1
                border.color: Theme.controlBorder

                Text {
                    anchors.centerIn: parent
                    text: "关闭"
                    color: Theme.textSecondary
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fontSmall + 1
                }

                MouseArea {
                    id: closeAboutPointer
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: aboutPopup.close()
                }
            }
        }
    }

    Component.onCompleted: {
        root.session.attachCanvas(canvasView.board);
    }
}
