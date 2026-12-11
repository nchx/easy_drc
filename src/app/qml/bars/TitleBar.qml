import QtQuick
import QtQuick.Window
import EasyDRC 1.0
import "../components"

// 顶部应用栏：品牌、菜单、文档标签、规则组/执行入口与窗口按钮。
// 视觉上属于无边框窗口的标题栏，拖动与缩放由 WindowHelper 交给原生窗口。
Item {
    id: root
    required property ProjectSession session
    signal aboutRequested()

    width: parent ? parent.width : 0
    height: Theme.titleBarHeight

    property var fileItems: [
        { kind: "item", text: "打开目录", action: "openDirectory" },
        { kind: "item", text: "打开归档", action: "openArchive" },
        { kind: "separator" },
        { kind: "item", text: "保存", action: "save", shortcut: "Ctrl+S" },
        { kind: "item", text: "另存为 ODB++", action: "saveAsOdb" },
        { kind: "separator" },
        { kind: "item", text: "关闭工程", action: "closeProject" }
    ]
    property var viewItems: [
        { kind: "check", text: "工程 / 图层", action: "toggleDock",
          checkable: true, checked: root.session.leftDockVisible }
    ]
    property var helpItems: [
        { kind: "item", text: "关于 EasyDRC", action: "about" },
        { kind: "item", text: "使用说明", action: "documentation" }
    ]
    property var ruleItems: [
        { kind: "item", text: "默认铜间距", action: "默认铜间距" },
        { kind: "item", text: "电源铜间距", action: "电源铜间距" },
        { kind: "item", text: "信号线间距", action: "信号线间距" }
    ]

    Rectangle {
        anchors.fill: parent
        color: Theme.chromeBg
    }

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 1
        color: Theme.chromeLine
    }

    // 空白标题栏区域的拖动/双击最大化。声明在业务控件之前，命中优先级更低。
    MouseArea {
        anchors.fill: parent
        property point pressPoint
        property bool dragging: false
        onPressed: function(mouse) {
            pressPoint = Qt.point(mouse.x, mouse.y);
            dragging = false;
        }
        onPositionChanged: function(mouse) {
            if (!pressed || dragging)
                return;
            if (Math.abs(mouse.x - pressPoint.x) + Math.abs(mouse.y - pressPoint.y) > 4) {
                dragging = true;
                WindowHelper.startMove(Window.window);
            }
        }
        onDoubleClicked: {
            if (Window.window.visibility === Window.Maximized)
                Window.window.showNormal();
            else
                Window.window.showMaximized();
        }
    }

    Row {
        id: leftCluster
        x: 12
        anchors.verticalCenter: parent.verticalCenter
        height: 28
        spacing: 0

        Item {
            width: 16
            height: 28

            LogoMark {
                anchors.centerIn: parent
            }
        }

        Text {
            height: 28
            verticalAlignment: Text.AlignVCenter
            leftPadding: 7
            text: "EasyDRC"
            color: Theme.textPrimary
            font.family: Theme.fontFamily
            font.pixelSize: 15
            font.bold: true
        }

        Item {
            width: 10
        }

        AppMenuButton {
            objectName: "fileMenuButton"
            text: "文件"
            items: root.fileItems
            onActionTriggered: function(action) {
                // 文件动作按需求只复刻入口，不接工程打开/保存实现。
                if (action === "closeProject")
                    root.session.leftDockVisible = root.session.leftDockVisible;
            }
        }

        AppMenuButton {
            objectName: "viewMenuButton"
            text: "视图"
            items: root.viewItems
            onActionTriggered: function(action, checked) {
                if (action === "toggleDock")
                    root.session.leftDockVisible = checked;
            }
        }

        AppMenuButton {
            objectName: "helpMenuButton"
            text: "帮助"
            items: root.helpItems
            onActionTriggered: function(action) {
                if (action === "about")
                    root.aboutRequested();
            }
        }

        Item {
            width: 8
        }

        Item {
            width: 1
            height: 28

            Rectangle {
                anchors.centerIn: parent
                width: 1
                height: 18
                color: Theme.chromeLine
            }
        }
    }

    Item {
        id: tabStrip
        anchors.left: leftCluster.right
        anchors.leftMargin: 10
        anchors.right: rightCluster.left
        anchors.rightMargin: 10
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        clip: true

        Row {
            anchors.verticalCenter: parent.verticalCenter
            spacing: 6

            Rectangle {
                id: docTab
                height: 28
                width: Math.min(330, Math.max(175, tabLabel.implicitWidth + 60))
                radius: 4
                color: Theme.tabBg

                Text {
                    id: tabLabel
                    x: 12
                    width: docTab.width - 50
                    anchors.verticalCenter: parent.verticalCenter
                    text: root.session.documentTitle
                    color: Theme.textPrimary
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fontBody
                    elide: Text.ElideRight
                }

                Text {
                    anchors.right: parent.right
                    anchors.rightMargin: 10
                    anchors.verticalCenter: parent.verticalCenter
                    text: "×"
                    color: tabClosePointer.containsMouse ? Theme.textPrimary : Theme.textSecondary
                    font.family: Theme.fontFamily
                    font.pixelSize: 15
                }

                MouseArea {
                    id: tabClosePointer
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    width: 30
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {}
                }
            }

            Item {
                width: 26
                height: 28

                Text {
                    anchors.centerIn: parent
                    text: "+"
                    color: plusPointer.containsMouse ? Theme.textPrimary : Theme.textSecondary
                    font.family: Theme.fontFamily
                    font.pixelSize: 18
                }

                MouseArea {
                    id: plusPointer
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {}
                }
            }
        }
    }

    Row {
        id: rightCluster
        anchors.right: parent.right
        anchors.rightMargin: 6
        anchors.verticalCenter: parent.verticalCenter
        height: 28
        spacing: 8

        AppMenuButton {
            outlined: true
            text: root.session.ruleButtonText
            labelWidth: 148
            popupWidth: 190
            items: root.ruleItems
            onActionTriggered: function(action) {
                root.session.setRuleGroup(action);
            }
        }

        Rectangle {
            id: executeButton
            width: 76
            height: 28
            radius: 4
            color: executePointer.containsMouse ? Theme.executeBgHover : Theme.executeBg
            border.width: 1
            border.color: Theme.accentBorder

            Row {
                anchors.centerIn: parent
                spacing: 5

                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: "▷"
                    color: Theme.accent
                    font.family: Theme.fontFamily
                    font.pixelSize: 12
                }

                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: "执行"
                    color: Theme.textPrimary
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fontBody
                }
            }

            MouseArea {
                id: executePointer
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: {}
            }
        }

        TextButton {
            height: 28
            text: "⚙ 规则组管理"
            fontPixelSize: Theme.fontBody
            onClicked: {}
        }

        Row {
            height: 28
            spacing: 0

            WindowControlButton {
                glyph: "—"
                onClicked: Window.window.showMinimized()
            }
            WindowControlButton {
                glyph: Window.window.visibility === Window.Maximized ? "❐" : "□"
                onClicked: {
                    if (Window.window.visibility === Window.Maximized)
                        Window.window.showNormal();
                    else
                        Window.window.showMaximized();
                }
            }
            WindowControlButton {
                glyph: "×"
                danger: true
                onClicked: Window.window.close()
            }
        }
    }
}
