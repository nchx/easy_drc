import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQml
import EasyDRC 1.0
import "."

// ApplicationWindow.menuBar 使用的自定义菜单栏：左侧菜单，右侧工程操作。
Rectangle {
    id: root

    required property ProjectWorkspace workspace
    property var cam: null

    property bool inspectorVisible: true
    signal openDirectoryRequested()
    signal closeProjectRequested()
    signal openArchiveRequested()
    signal exportGerberRequested()
    signal exportFabricationRequested()
    signal exportOdbRequested()
    signal aboutRequested()
    signal manageDfmRequested()
    signal exportCurrent3DModelRequested()

    implicitHeight: Theme.titleBarHeight
    color: Theme.chromeBg

    function openMenu(name) {
        switch (String(name).toLowerCase()) {
        case "file":
            fileMenu.open();
            return true;
        case "view":
            viewMenu.open();
            return true;
        case "edit":
            if (!editMenu.enabled) return false;
            editMenu.open();
            return true;
        case "tools":
            toolsMenu.open();
            return true;
        case "help":
            helpMenu.open();
            return true;
        default:
            return false;
        }
    }

    function triggerAction(name) {
        switch (String(name).toLowerCase()) {
        case "create3dmodel":
            if (!create3DModelAction.enabled)
                return false;
            create3DModelAction.trigger();
            return true;
        case "exportcurrent3dmodelstep":
            if (!exportCurrent3DModelStep.enabled)
                return false;
            exportCurrent3DModelStep.trigger();
            return true;
        default:
            return false;
        }
    }

    Action {
        id: closeProjectAction
        objectName: "closeProject"
        text: "关闭工程"
        enabled: root.workspace.currentSession.hasProject
        shortcut: StandardKey.Close
        onTriggered: root.closeProjectRequested()
    }

    Action {
        id: openArchiveAction
        objectName: "openArchive"
        text: "打开 ODB++ 归档…"
        shortcut: StandardKey.Open
        onTriggered: root.openArchiveRequested()
    }

    Action {
        id: exportCurrent3DModelStep
        objectName: "exportCurrent3DModelStep"
        text: "导出当前 3D 模型为 STEP…"
        enabled: root.workspace.activeDocumentViewKind === "3d"
                 && root.workspace.currentSession.board3DCanExportStep
                 && !root.workspace.currentSession.board3DStepExportBusy
        onTriggered: root.exportCurrent3DModelRequested()
    }

    Action {
        id: create3DModelAction
        objectName: "create3DModel"
        text: "创建3D模型"
        enabled: root.workspace.currentSession.board3DCanCreate
        shortcut: "Ctrl+Shift+3"
        onTriggered: root.workspace.currentSession.create3DModel()
    }

    Action {
        id: autoTileAction
        objectName: "tileLayoutAuto"
        text: "自动网格"
        checkable: true
        onTriggered: root.workspace.tileLayout = "auto"
    }

    Action {
        id: horizontalTileAction
        objectName: "tileLayoutHorizontal"
        text: "水平平铺"
        checkable: true
        onTriggered: root.workspace.tileLayout = "horizontal"
    }

    Action {
        id: verticalTileAction
        objectName: "tileLayoutVertical"
        text: "垂直平铺"
        checkable: true
        onTriggered: root.workspace.tileLayout = "vertical"
    }

    ActionGroup {
        id: tileLayoutGroup
        exclusive: true
        actions: [autoTileAction, horizontalTileAction, verticalTileAction]
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        MenuBar {
            id: menuBar
            Layout.fillHeight: true
            Layout.preferredWidth: implicitWidth
            spacing: 0
            palette.window: Theme.chromeBg
            palette.windowText: Theme.textPrimary
            palette.base: Theme.panelBg
            palette.text: Theme.textPrimary
            palette.button: Theme.chromeBg
            palette.buttonText: Theme.textPrimary
            palette.highlight: Theme.selectedBg
            palette.highlightedText: Theme.textPrimary
            palette.light: Theme.selectedBg
            palette.midlight: Theme.hoverBg
            palette.mid: Theme.controlBorder
            palette.dark: Theme.chromeLine

            background: Rectangle {
                color: "transparent"
            }

            delegate: MenuBarItem {
                id: menuItem
                implicitHeight: menuBar.height
                leftPadding: 11
                rightPadding: 11
                contentItem: Text {
                    text: menuItem.text
                    color: menuItem.highlighted ? Theme.textPrimary : Theme.textSecondary
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fontBody
                    verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle {
                    color: menuItem.down || menuItem.highlighted ? Theme.selectedBg : "transparent"
                }
            }

            AppMenu {
                id: fileMenu
                objectName: "fileMenu"
                title: "文件"

                MenuItem {
                    objectName: "openDirectory"
                    text: "打开 ODB++ 目录…"
                    onTriggered: root.openDirectoryRequested()
                }
                MenuItem {
                    action: openArchiveAction
                }
                MenuSeparator {}
                MenuItem {
                    objectName: "exportFabrication"
                    text: "导出 PCB 生产资料包 (.zip)…"
                    enabled: root.workspace.currentSession.hasProject && !root.workspace.odbExportBusy
                    onTriggered: root.exportFabricationRequested()
                }
                MenuItem {
                    objectName: "exportGerber"
                    text: "导出 Gerber 图层…"
                    enabled: root.workspace.currentSession.hasProject && !root.workspace.odbExportBusy
                    onTriggered: root.exportGerberRequested()
                }
                MenuItem {
                    objectName: "exportOdb"
                    text: root.workspace.odbExportBusy ? "正在导出…" : "导出 ODB++ 归档 (.tgz)…"
                    enabled: root.workspace.currentSession.hasProject && !root.workspace.odbExportBusy
                             && !root.workspace.currentSession.dirty
                    onTriggered: root.exportOdbRequested()
                    ToolTip.visible: hovered
                    ToolTip.text: root.workspace.currentSession.dirty ? "工程已修改，请导出 Gerber 图层。"
                                  : "导出导入时的完整工程，包含所有 Step 及附加文件。"
                    ToolTip.delay: 400
                }
                MenuItem {
                    action: exportCurrent3DModelStep
                    ToolTip.visible: hovered
                    ToolTip.text: enabled
                                  ? "导出当前活动的最终 OCCT 板体 B-Rep。"
                                  : "需要活动 3D 模型、有效闭合 B-Rep，且当前没有导出任务。"
                    ToolTip.delay: 400
                }
                MenuSeparator {}
                MenuItem {
                    action: closeProjectAction
                }
            }

            AppMenu {
                id: editMenu
                objectName: "editMenu"
                title: "编辑"
                enabled: !!root.cam && root.cam.visible
                MenuItem { text: "撤销    Ctrl+Z"; enabled: root.workspace.currentSession.canUndo; onTriggered: root.cam.action("undo") }
                MenuItem { text: "重做    Ctrl+Y"; enabled: root.workspace.currentSession.canRedo; onTriggered: root.cam.action("redo") }
                MenuSeparator {}
                AppMenu {
                    title: "添加"
                    MenuItem { text: "直线"; onTriggered: root.cam.choose("line") }
                    MenuItem { text: "三点弧"; onTriggered: root.cam.choose("arc") }
                    MenuItem { text: "圆心弧"; onTriggered: root.cam.choose("centerArc") }
                    MenuItem { text: "轮廓面"; onTriggered: root.cam.choose("contour") }
                    MenuItem { text: "矩形面"; onTriggered: root.cam.choose("rect") }
                    MenuItem { text: "圆焊盘"; onTriggered: root.cam.choose("circle") }
                    MenuItem { text: "矩形焊盘"; onTriggered: root.cam.choose("pad") }
                }
                AppMenu {
                    title: "修改"
                    enabled: !!root.cam && root.cam.editable
                    MenuItem { text: "属性"; onTriggered: root.cam.propertiesRequested() }
                    MenuItem { text: "移动"; onTriggered: root.cam.choose("move") }
                    MenuItem { text: "复制"; onTriggered: root.cam.choose("copy") }
                    MenuItem { text: "旋转"; onTriggered: root.cam.choose("rotate") }
                    MenuItem { text: "水平轴镜像"; onTriggered: root.cam.choose("mirrorX") }
                    MenuItem { text: "垂直轴镜像"; onTriggered: root.cam.choose("mirrorY") }
                }
                MenuItem { text: "删除    Delete"; enabled: !!root.cam && root.cam.editable; onTriggered: root.cam.action("delete") }
                MenuSeparator {}
                MenuItem { text: "全选参与层    Ctrl+A"; onTriggered: { root.cam.choose("select"); root.cam.session.camSelectAll(); } }
                MenuItem { text: "取消选择    Esc"; onTriggered: { root.cam.choose("select"); root.cam.session.clearPicked(); } }
            }
            AppMenu {
                id: viewMenu
                objectName: "viewMenu"
                title: "视图"

                MenuItem {
                    id: projectDockItem
                    objectName: "projectDockAction"
                    text: "工程 / 图层"
                    checkable: true
                    onTriggered: root.workspace.leftDockVisible = checked
                }
                MenuItem {
                    id: inspectorItem
                    objectName: "inspectorDockAction"
                    text: "对象参数 / 选择过滤"
                    checkable: true
                    onTriggered: root.inspectorVisible = checked
                }
                MenuItem {
                    id: outputDockItem
                    objectName: "outputDockAction"
                    text: "日志 / 检查结果"
                    checkable: true
                    onTriggered: root.workspace.outputVisible = checked
                }
                MenuSeparator {}
                AppMenu {
                    objectName: "tileLayoutMenu"
                    title: "平铺方式"

                    MenuItem {
                        action: autoTileAction
                    }
                    MenuItem {
                        action: horizontalTileAction
                    }
                    MenuItem {
                        action: verticalTileAction
                    }
                }
            }

            AppMenu {
                id: toolsMenu
                objectName: "toolsMenu"
                title: "工具"

                MenuItem {
                    action: create3DModelAction
                }
            }

            AppMenu {
                id: helpMenu
                objectName: "helpMenu"
                title: "帮助"

                MenuItem {
                    text: "关于 EasyDRC"
                    onTriggered: root.aboutRequested()
                }
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
        }

        HeaderControls {
            Layout.fillHeight: true
            workspace: root.workspace

            onOpenDirectoryRequested: root.openDirectoryRequested()
            onOpenArchiveRequested: root.openArchiveRequested()
            onManageDfmRequested: root.manageDfmRequested()
        }
    }

    Binding {
        target: projectDockItem
        property: "checked"
        value: root.workspace.leftDockVisible
        restoreMode: Binding.RestoreBindingOrValue
    }

    Binding {
        target: inspectorItem
        property: "checked"
        value: root.inspectorVisible
    }

    Binding {
        target: outputDockItem
        property: "checked"
        value: root.workspace.outputVisible
        restoreMode: Binding.RestoreBindingOrValue
    }

    Binding {
        target: autoTileAction
        property: "checked"
        value: root.workspace.tileLayout === "auto"
        restoreMode: Binding.RestoreBindingOrValue
    }

    Binding {
        target: horizontalTileAction
        property: "checked"
        value: root.workspace.tileLayout === "horizontal"
        restoreMode: Binding.RestoreBindingOrValue
    }

    Binding {
        target: verticalTileAction
        property: "checked"
        value: root.workspace.tileLayout === "vertical"
        restoreMode: Binding.RestoreBindingOrValue
    }

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 1
        color: Theme.chromeLine
    }

}
