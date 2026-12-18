import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import EasyDRC 1.0
import "../components"
import "../shell"

// “工程”标签页：ODB++ Steps、器件、网络、3D 模型、参考结构、空间约束。
Item {
    id: root
    objectName: "projectPanel"
    required property ProjectWorkspace workspace
    signal exportBoard3DStepRequested(string modelKey)

    function boardInfoLines(session, key) {
        let properties = ({});
        if (session && typeof session.board3DProperties === "function")
            properties = session.board3DProperties(key) || ({});
        if ((!properties || Object.keys(properties).length === 0) &&
            session && session.activeBoardModelKey === key)
            properties = session.board3DInfo || ({});

        const lines = [];
        function add(label, value, suffix) {
            if (value === undefined || value === null || value === "")
                return;
            lines.push(label + "  " + value + (suffix || ""));
        }

        add("模型", properties.stepName || properties.step || "");
        add("状态", properties.status || properties.state || "");
        add("板厚", Number(properties.thicknessMm) > 0
                     ? Number(properties.thicknessMm).toFixed(5).replace(/0+$/, "").replace(/\.$/, "")
                     : "", " mm");
        add("板厚参数", properties.thicknessMode || "");
        add("厚度来源", properties.thicknessSource || properties.source || "");
        add("OCCT B-Rep", properties.brepStatus || "");
        if (properties.brepSolidCount !== undefined)
            add("实体数量", properties.brepSolidCount);
        if (properties.brepFaceCount !== undefined)
            add("实体面数", properties.brepFaceCount);
        if (properties.brepShellCount !== undefined)
            add("实体壳数", properties.brepShellCount);
        if (properties.brepWireCount !== undefined)
            add("边界线数", properties.brepWireCount);
        if (properties.brepEdgeCount !== undefined)
            add("实体边数", properties.brepEdgeCount);
        if (properties.brepBadEdgeCount !== undefined)
            add("异常边数", properties.brepBadEdgeCount);
        if (properties.brepAnalyzerSkipped !== undefined)
            add("B-Rep 校验", properties.brepAnalyzerSkipped
                ? "大图分项校验" : "完整 Analyzer");
        if (Number(properties.brepVolumeMm3) > 0)
            add("实体体积", Number(properties.brepVolumeMm3).toFixed(4), " mm³");
        if (Number(properties.brepSurfaceAreaMm2) > 0)
            add("实体表面积", Number(properties.brepSurfaceAreaMm2).toFixed(4), " mm²");
        add("外观贴图", properties.textureStatus || "");
        if (properties.texturePixelsPerMm > 0)
            add("贴图密度", Number(properties.texturePixelsPerMm).toFixed(2), " px/mm");
        add("顶点", properties.vertexCount || properties.vertices || "");
        let triangles = properties.triangleCount;
        if (triangles === undefined && properties.indices !== undefined)
            triangles = Number(properties.indices) / 3;
        if (triangles === undefined)
            triangles = properties.triangles;
        add("三角形", triangles !== undefined ? Math.round(Number(triangles)) : "");
        add("顶面三角", properties.topTriangles);
        add("底面三角", properties.bottomTriangles);
        add("侧壁三角", properties.wallTriangles);
        add("贯通圆孔", properties.resolvedThroughHoles !== undefined
                         ? properties.resolvedThroughHoles : properties.throughHoleCount);
        add("贯通槽", properties.resolvedThroughSlots !== undefined
                       ? properties.resolvedThroughSlots : properties.throughSlotCount);
        add("盲孔", properties.resolvedBlindHoles);
        add("埋孔", properties.resolvedBuriedHoles);
        add("有限深度槽", properties.resolvedFiniteDepthSlots);
        add("ROUT 层", properties.routLayers);
        add("已解释 ROUT", properties.resolvedRoutFeatures);
        add("轮廓证据层", properties.routProfileEvidenceLayers);
        add("未解释 ROUT", properties.unhandledRoutFeatures);
        add("跳过孔槽", properties.skippedDrills !== undefined
                         ? properties.skippedDrills
                         : (properties.skippedDrillCount || properties.skippedHoleCount));
        add("重复孔槽", properties.duplicateDrillsMerged);
        if (properties.usedDelabellaMesh !== undefined)
            add("网格算法", properties.usedDelabellaMesh
                ? "Delabella" : "默认");
        if (properties.closedManifold !== undefined)
            add("显示网格闭合", properties.closedManifold ? "是" : "否");
        if (properties.elapsedMs !== undefined)
            add("构建耗时", Number(properties.elapsedMs).toFixed(1), " ms");
        const diagnostics = properties.allDiagnostics || properties.diagnostics;
        if (Array.isArray(diagnostics) && diagnostics.length > 0)
            lines.push("", "诊断：" + diagnostics.join("\n"));
        else if (typeof diagnostics === "string" && diagnostics.length > 0)
            lines.push("", "诊断：" + diagnostics);
        if (properties.error)
            lines.push("", "错误：" + properties.error);
        return lines.length > 0 ? lines.join("\n") : "暂无已加载的模型属性。";
    }

    function canExportBoardModel(session, key) {
        return !!session && !!key && key.length > 0
               && session.canExportBoardModelStep(key);
    }

    ListView {
        id: list
        anchors.fill: parent
        anchors.topMargin: 6
        anchors.bottomMargin: 6
        clip: true
        model: root.workspace.projectsTree
        boundsBehavior: Flickable.StopAtBounds

        delegate: TreeRow {
            id: treeRow
            objectName: "projectTreeRow_" + model.key
            label: model.label
            badge: model.badge
            nodeKind: model.kind
            depth: model.depth
            expanded: model.expanded
            expandable: model.expandable
            selected: model.selected
            muted: model.muted
            dot: model.dot
            projectActive: model.projectActive
            onToggled: root.workspace.projectsTree.toggle(index)
            onCloseRequested: root.workspace.projectsTree.close(index)
            onActivated: {
                if (model.kind === "step")
                    root.workspace.currentSession.activateStep(model.label);
                else if (model.kind === "item")
                    root.workspace.currentSession.selectTreeObject(model.key);
                else if (model.kind === "board")
                    root.workspace.currentSession.openBoardModel(model.key);
            }
            onContextMenuRequested: function(x, y) {
                const position = treeRow.mapToItem(Overlay.overlay, x, y);
                if (model.kind === "job") {
                    projectContextMenu.projectIndex = model.projectIndex;
                    projectContextMenu.popup(position.x, position.y);
                    return;
                }
                if (model.kind !== "board")
                    return;
                root.workspace.activateProject(model.projectIndex);
                boardContextMenu.boardKey = model.key;
                boardContextMenu.boardLabel = model.label;
                boardContextMenu.canExport =
                    root.canExportBoardModel(root.workspace.currentSession,
                                             model.key);
                boardContextMenu.popup(position.x, position.y);
            }
        }

        ScrollBar.vertical: PanelScrollBar { flickable: list }
    }

    AppMenu {
        id: projectContextMenu
        parent: Overlay.overlay
        property int projectIndex: -1

        MenuItem {
            text: "打开 2D 视图"
            onTriggered: root.workspace.openDocument2DView(
                             projectContextMenu.projectIndex)
        }
    }

    AppMenu {
        id: boardContextMenu
        objectName: "board3DContextMenu"
        parent: Overlay.overlay
        property string boardKey
        property string boardLabel
        property bool canExport: false

        MenuItem {
            text: "打开"
            onTriggered: root.workspace.currentSession.openBoardModel(boardContextMenu.boardKey)
        }
        MenuItem {
            objectName: "exportBoard3DStep"
            text: "导出 STEP…"
            enabled: boardContextMenu.canExport
                     && !root.workspace.currentSession.board3DStepExportBusy
            onTriggered: root.exportBoard3DStepRequested(
                             boardContextMenu.boardKey)
            ToolTip.visible: hovered
            ToolTip.text: "导出最终 OCCT 板体 B-Rep。"
                          + "铜、阻焊和丝印显示贴图不会进入 STEP 实体。"
            ToolTip.delay: 400
        }
        MenuItem {
            text: "查看属性"
            onTriggered: {
                propertiesTitle.text = boardContextMenu.boardLabel;
                propertiesText.text = root.boardInfoLines(root.workspace.currentSession,
                                                          boardContextMenu.boardKey);
                boardPropertiesDialog.open();
            }
        }
        MenuSeparator {}
        MenuItem {
            text: "删除"
            onTriggered: {
                deleteDialog.boardKey = boardContextMenu.boardKey;
                deleteDialog.boardLabel = boardContextMenu.boardLabel;
                deleteDialog.open();
            }
        }
    }

    Dialog {
        id: boardPropertiesDialog
        objectName: "board3DPropertiesDialog"
        anchors.centerIn: Overlay.overlay
        modal: true
        title: "3D 模型属性"
        width: Math.min(520, root.width - 32)
        standardButtons: Dialog.Close

        contentItem: ColumnLayout {
            spacing: 10

            Text {
                id: propertiesTitle
                Layout.fillWidth: true
                color: Theme.textPrimary
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontTitle
                font.bold: true
                elide: Text.ElideRight
            }

            ScrollView {
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(320, propertiesText.implicitHeight + 16)
                clip: true

                TextArea {
                    id: propertiesText
                    readOnly: true
                    wrapMode: TextEdit.WrapAnywhere
                    selectByMouse: true
                    color: Theme.textSecondary
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fontBody
                    palette.base: Theme.fieldBg
                    palette.text: Theme.textSecondary
                    background: Rectangle {
                        color: Theme.fieldBg
                        radius: 4
                        border.color: Theme.controlBorder
                    }
                }
            }
        }

        background: Rectangle {
            color: Theme.panelBg
            radius: Theme.radiusLarge
            border.color: Theme.controlBorder
        }
    }

    Dialog {
        id: deleteDialog
        objectName: "deleteBoard3DModelDialog"
        anchors.centerIn: Overlay.overlay
        modal: true
        title: "删除 3D 模型"
        property string boardKey
        property string boardLabel
        standardButtons: Dialog.Cancel | Dialog.Ok

        contentItem: Text {
            width: 380
            text: "删除“" + deleteDialog.boardLabel + "”？\n\n"
                  + "仅删除派生 3D 模型，不改变板框、钻孔、图层或其他 Step。"
            color: Theme.textPrimary
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontBody
            wrapMode: Text.WordWrap
        }
        background: Rectangle {
            color: Theme.panelBg
            radius: Theme.radiusLarge
            border.color: Theme.controlBorder
        }
        onAccepted: root.workspace.currentSession.deleteBoardModel(boardKey)
    }
}
