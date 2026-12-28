import QtQuick
import QtCore
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import EasyDRC 1.0
import "shell"
import "panels"
import "components"
import "features/dfm"
import "features/cam"

// EasyDRC 的纯 QML 应用根窗口。业务状态由 ProjectWorkspace/ProjectSession 提供。
ApplicationWindow {
    id: root

    required property ProjectWorkspace workspace
    property string threeDViewPreset: "oblique"
    property int threeDViewRequest: 0
    property int viewFocusRequest: 0
    readonly property var activeDocumentView: {
        const views = workspace.documentViews || [];
        const key = workspace.activeDocumentViewKey;
        for (let index = 0; index < views.length; ++index) {
            if (views[index].viewKey === key)
                return views[index];
        }
        return null;
    }
    readonly property string windowDocumentTitle: {
        if (!workspace.currentSession.hasProject)
            return "EasyDRC";
        const kind = workspace.activeDocumentViewKind;
        const stepName = activeDocumentView && activeDocumentView.stepName
                         ? activeDocumentView.stepName
                         : workspace.currentSession.stepName;
        return workspace.currentSession.jobName
               + (workspace.currentSession.dirty ? " *" : "")
               + (kind.length > 0 ? " / " + kind.toUpperCase() : " / 未打开视图")
               + " · " + stepName + " - EasyDRC";
    }

    readonly property int documentViewCount: (workspace.documentViews || []).length

    function autoGridColumns(count) {
        return count <= 1 ? 1 : (count <= 4 ? 2 : 3);
    }

    function gridColumns(layout, count) {
        if (count <= 0)
            return 1;
        if (layout === "horizontal")
            return count;
        if (layout === "vertical")
            return 1;
        return autoGridColumns(count);
    }

    function gridRows(layout, count) {
        if (count <= 0)
            return 1;
        if (layout === "horizontal")
            return 1;
        if (layout === "vertical")
            return count;
        return 0;
    }

    function openMenu(name) {
        return mainMenuBar ? mainMenuBar.openMenu(name) : false;
    }

    function create3DModel() {
        return mainMenuBar ? mainMenuBar.triggerAction("create3DModel") : false;
    }

    function safeStepExportName(value, fallback) {
        let name = String(value || "").trim();
        name = name.replace(/[<>:"/\\|?*\u0000-\u001f]+/g, "-");
        name = name.replace(/\s+/g, " ").replace(/[. ]+$/g, "");
        if (name.length === 0)
            name = String(fallback || "board");
        return name.slice(0, 120);
    }

    function makeStepExportFileName(projectName, stepName) {
        let project = root.safeStepExportName(projectName, "project")
                      .replace(/-+$/g, "");
        let step = root.safeStepExportName(stepName, "board")
                   .replace(/^-+/g, "");
        if (project.length === 0)
            project = "project";
        if (step.length === 0)
            step = "board";
        return project + "-" + step + ".step";
    }

    function localFileUrl(pathValue) {
        let path = String(pathValue || "").replace(/\\/g, "/");
        if (/^[A-Za-z]:\//.test(path))
            return "file:///" + encodeURI(path).replace(/#/g, "%23");
        if (path.startsWith("//"))
            return "file:" + encodeURI(path).replace(/#/g, "%23");
        if (path.startsWith("/"))
            return "file://" + encodeURI(path).replace(/#/g, "%23");
        return "file:///" + encodeURI(path).replace(/#/g, "%23");
    }

    function requestStepExport(modelKey) {
        const session = root.workspace.currentSession;
        if (!session || !session.hasProject || !modelKey || modelKey.length === 0)
            return false;
        if (!session.canExportBoardModelStep(modelKey)
                || session.board3DStepExportBusy)
            return false;
        const properties = session.board3DProperties(modelKey) || ({});

        const stepName = properties.stepName || properties.step
                         || session.stepName || "board";
        const fileName = root.makeStepExportFileName(session.jobName, stepName);
        const documentsUrl = String(
            StandardPaths.writableLocation(StandardPaths.DocumentsLocation) || "");
        let suggestedFile;
        if (documentsUrl.length > 0) {
            suggestedFile = documentsUrl.replace(/\/+$/, "")
                            + "/" + encodeURIComponent(fileName);
        } else {
            const sourceUrl = root.localFileUrl(session.sourcePath)
                                  .replace(/\/+$/, "");
            suggestedFile = sourceUrl + "/" + encodeURIComponent(fileName);
        }
        board3DStepExportDialog.requestedModelKey = modelKey;
        board3DStepExportDialog.requestedSession = session;
        board3DStepExportDialog.suggestedFile = suggestedFile;
        board3DStepExportDialog.currentFile =
            board3DStepExportDialog.suggestedFile;
        board3DStepExportDialog.open();
        return true;
    }

    function set3DView(preset) {
        const name = String(preset).toLowerCase();
        if (name !== "top" && name !== "bottom" && name !== "oblique" && name !== "iso")
            return false;
        root.threeDViewPreset = name === "iso" ? "oblique" : name;
        root.threeDViewRequest += 1;
        return true;
    }

    function syncThicknessDialog() {
        if (root.workspace.currentSession.board3DThicknessRequired) {
            if (!thicknessDialog.opened)
                thicknessDialog.open();
        } else if (thicknessDialog.opened) {
            thicknessDialog.close();
        }
    }

    function syncDocumentViews() {
        const next = root.workspace.documentViews || [];
        const nextKeys = {};
        for (let index = 0; index < next.length; ++index)
            nextKeys[next[index].viewKey] = true;
        for (let index = documentViewModel.count - 1; index >= 0; --index) {
            if (!nextKeys[documentViewModel.get(index).viewKey])
                documentViewModel.remove(index);
        }

        const roles = ["kind", "projectIndex", "modelKey", "viewKey"];
        for (let target = 0; target < next.length; ++target) {
            const view = next[target];
            let current = -1;
            for (let scan = target; scan < documentViewModel.count; ++scan) {
                if (documentViewModel.get(scan).viewKey === view.viewKey) {
                    current = scan;
                    break;
                }
            }
            if (current < 0) {
                documentViewModel.insert(target, {
                    "kind": view.kind || "2d",
                    "projectIndex": view.projectIndex,
                    "modelKey": view.modelKey || "",
                    "viewKey": view.viewKey,
                    "session": view.session
                });
                continue;
            }
            if (current !== target)
                documentViewModel.move(current, target, 1);
            const existing = documentViewModel.get(target);
            for (let roleIndex = 0; roleIndex < roles.length; ++roleIndex) {
                const role = roles[roleIndex];
                const raw = view[role];
                const value = raw === undefined || raw === null ? "" : raw;
                if (existing[role] !== value)
                    documentViewModel.setProperty(target, role, value);
            }
        }
    }

    function openDfmManager() {
        if (!workspace.currentSession.hasProject)
            return false;
        dfmRuleManager.open();
        return true;
    }

    function selectDfmRule(nameOrIndex) {
        return dfmRuleManager.ruleEditor
                ? dfmRuleManager.ruleEditor.selectRuleByName(String(nameOrIndex))
                : false;
    }

    objectName: "easyDrcWindow"
    visible: false
    width: 1600
    height: 930
    minimumWidth: 760
    minimumHeight: 520
    color: Theme.windowBg
    palette.window: Theme.panelBg
    palette.windowText: Theme.textPrimary
    palette.base: Theme.fieldBg
    palette.alternateBase: Theme.panelBandBg
    palette.text: Theme.textPrimary
    palette.placeholderText: Theme.textMuted
    palette.button: Theme.chromeBg
    palette.buttonText: Theme.textPrimary
    palette.brightText: Theme.textPrimary
    palette.highlight: Theme.selectedBg
    palette.highlightedText: Theme.textPrimary
    palette.light: Theme.selectedBg
    palette.midlight: Theme.hoverBg
    palette.mid: Theme.controlBorder
    palette.dark: Theme.chromeLine
    title: windowDocumentTitle

    menuBar: MainMenuBar {
        id: mainMenuBar
        workspace: root.workspace
        cam: camBar
        onCloseProjectRequested: {
            if (root.workspace.currentSession.dirty)
                discardChanges.ask(root.workspace.currentSession);
            else root.workspace.closeActiveProject();
        }
        onOpenDirectoryRequested: openDirectoryDialog.open()
        onOpenArchiveRequested: openArchiveDialog.open()
        onExportFabricationRequested: {
            const s = root.workspace.currentSession;
            fabFolder.session = s;
            fabFolder.stepName = s.stepName;
            fabFolder.revision = s.revisionLabel;
            fabFolder.open();
        }
        onExportGerberRequested: {
            const s = root.workspace.currentSession;
            gerberDialog.session = s;
            gerberDialog.stepName = s.stepName;
            gerberDialog.revision = s.revisionLabel;
            gerberRows.model = root.workspace.gerberLayers();
            gerberDialog.open();
        }
        onExportOdbRequested: {
            const session = root.workspace.currentSession;
            const name = root.safeStepExportName(session.jobName, "board")
                             .replace(/\.(tar\.gz|tgz|zip|z)$/i, "");
            const folder = String(StandardPaths.writableLocation(StandardPaths.DocumentsLocation));
            odbExportDialog.requestedSession = session;
            odbExportDialog.currentFile = folder.replace(/\/+$/, "") + "/"
                                          + encodeURIComponent(name + "-export.tgz");
            odbExportDialog.open();
        }
        onAboutRequested: aboutDialog.open()
        onManageDfmRequested: root.openDfmManager()
        onExportCurrent3DModelRequested: {
            const view = root.activeDocumentView;
            root.requestStepExport(
                view && view.modelKey
                ? view.modelKey : root.workspace.currentSession.activeBoardModelKey);
        }
    }

    header: CamToolBar {
        id: camBar
        visible: root.workspace.activeDocumentViewKind === "2d" && session.hasProject
        session: root.workspace.currentSession
        onPropertiesRequested: mainMenuBar.inspectorVisible = true
    }

    footer: StatusBar {
        cam: camBar
        workspace: root.workspace
    }

    property bool confirmedExit: false
    onClosing: function(event) {
        if (confirmedExit) return;
        for (let i = 0; i < workspace.projectCount; ++i) {
            if (workspace.sessionAt(i).dirty) {
                event.accepted = false;
                discardChanges.ask(null);
                return;
            }
        }
    }
    Dialog {
        id: discardChanges
        objectName: "discardCamChanges"
        anchors.centerIn: parent
        modal: true
        title: "放弃 CAM 修改？"
        property ProjectSession project: null
        property bool exiting: false
        function ask(session) {
            project = session;
            exiting = !session;
            open();
        }
        contentItem: ColumnLayout {
            Label {
                Layout.preferredWidth: 360
                wrapMode: Text.Wrap
                textFormat: Text.PlainText
                text: (discardChanges.project ? discardChanges.project.jobName : "已打开的工程中")
                      + " 有 CAM 修改。关闭后修改将丢失。要保留加工图形，请先从文件菜单导出 Gerber。"
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                Button { text: "继续编辑"; onClicked: discardChanges.reject() }
                Button { text: "放弃并关闭"; onClicked: discardChanges.accept() }
            }
        }
        onAccepted: {
            if (exiting) {
                root.confirmedExit = true;
                root.close();
            } else if (project && project === root.workspace.currentSession) {
                root.workspace.closeActiveProject();
            }
        }
    }

    Shortcut {
        sequence: "Esc"
        enabled: root.workspace.currentSession.hasMarker && !camBar.drawing
        onActivated: root.workspace.currentSession.clearMarker()
    }

    FolderDialog {
        id: openDirectoryDialog
        title: "打开 ODB++ 目录"
        onAccepted: {
            const error = root.workspace.openProjectUrl(selectedFolder);
            if (error && error.length > 0)
                root.workspace.showOutput(ProjectWorkspace.LogTab);
        }
    }

    FileDialog {
        id: openArchiveDialog
        title: "打开 ODB++ 归档"
        fileMode: FileDialog.OpenFile
        nameFilters: [
            "ODB++ 归档 (*.tgz *.tar.gz *.tar *.zip *.gz *.gzip *.Z *.z)",
            "所有文件 (*)"
        ]
        onAccepted: {
            const error = root.workspace.openProjectUrl(selectedFile);
            if (error && error.length > 0)
                root.workspace.showOutput(ProjectWorkspace.LogTab);
        }
    }

    Dialog {
        id: gerberDialog
        objectName: "gerberDialog"
        property var session
        property string stepName
        property string revision
        property var selected: []
        title: "导出 Gerber · " + stepName
        modal: true
        anchors.centerIn: parent
        width: Math.min(root.width - 32, 420)
        standardButtons: Dialog.Ok | Dialog.Cancel
        contentItem: ColumnLayout {
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: gerberRows.count ? "选择图层。每层生成一个 .gbr 文件，保留原点，不含钻铣。" : "当前 Step 没有可导出图层。"
            }
            ScrollView {
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(root.height * 0.5, gerberColumn.implicitHeight)
                clip: true
                Column {
                    id: gerberColumn
                    Repeater {
                        id: gerberRows
                        CheckBox {
                            required property var modelData
                            enabled: modelData.issue.length === 0
                            checked: enabled
                            text: modelData.name + (enabled ? "" : " · " + modelData.issue)
                        }
                    }
                }
            }
        }
        onAccepted: {
            const indices = [];
            for (let i = 0; i < gerberRows.count; ++i)
                if (gerberRows.itemAt(i).checked) indices.push(i);
            selected = indices;
            if (indices.length) gerberFolder.open();
        }
    }
    FolderDialog {
        id: fabFolder
        property var session
        property string stepName
        property string revision
        title: "选择 PCB 生产资料包目录 · " + stepName
        onAccepted: root.workspace.exportGerber(session, stepName, revision, selectedFolder, [], true)
    }
    FolderDialog {
        id: gerberFolder
        title: "选择输出位置（自动新建 Gerber 子目录）"
        onAccepted: root.workspace.exportGerber(gerberDialog.session, gerberDialog.stepName,
            gerberDialog.revision, selectedFolder, gerberDialog.selected)
    }

    FileDialog {
        id: odbExportDialog
        objectName: "odbExportDialog"
        title: "导出完整 ODB++ 工程"
        fileMode: FileDialog.SaveFile
        defaultSuffix: "tgz"
        nameFilters: ["ODB++ 归档 (*.tgz)"]
        property var requestedSession
        onAccepted: {
            if (requestedSession)
                root.workspace.exportOdb(requestedSession, selectedFile);
            requestedSession = null;
        }
        onRejected: requestedSession = null
    }

    FileDialog {
        id: board3DStepExportDialog
        objectName: "board3DStepExportDialog"
        title: "导出 3D 板体为 STEP"
        fileMode: FileDialog.SaveFile
        defaultSuffix: "step"
        nameFilters: [
            "STEP 模型 (*.step *.stp)",
            "所有文件 (*)"
        ]
        property string requestedModelKey
        property var requestedSession
        property url suggestedFile
        onAccepted: {
            const key = requestedModelKey;
            const session = requestedSession;
            requestedModelKey = "";
            requestedSession = null;
            if (key.length > 0 && session)
                session.exportBoardModelStep(key, selectedFile);
        }
        onRejected: {
            requestedModelKey = "";
            requestedSession = null;
        }
    }

    Dialog {
        id: aboutDialog
        anchors.centerIn: Overlay.overlay
        modal: true
        title: "关于 EasyDRC"
        standardButtons: Dialog.Ok

        contentItem: Text {
            text: "EasyDRC · ODB++ 查看器\n纯 QML 应用壳层"
            color: Theme.textPrimary
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontBody
            wrapMode: Text.WordWrap
        }

        background: Rectangle {
            color: Theme.panelBg
            border.color: Theme.controlBorder
            radius: Theme.radiusLarge
        }
    }

    Dialog {
        id: thicknessDialog
        objectName: "board3DThicknessDialog"
        anchors.centerIn: Overlay.overlay
        modal: true
        title: "创建 3D 模型"
        width: Math.min(520, root.width - 40)
        closePolicy: Popup.CloseOnEscape
        property bool submitting: false
        readonly property var prompt: root.workspace.currentSession.board3DThicknessPrompt

        contentItem: ColumnLayout {
            width: parent ? parent.width : 480
            spacing: 12

            Text {
                Layout.fillWidth: true
                text: "Step  " + (thicknessDialog.prompt.stepName || "当前 Step")
                color: Theme.textPrimary
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontTitle
                font.bold: true
            }

            Text {
                Layout.fillWidth: true
                text: thicknessDialog.prompt.reason
                      || "板厚来源缺失或不可靠，需要为该模型指定厚度。"
                color: Theme.textSecondary
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontBody
                wrapMode: Text.WordWrap
            }

            Text {
                Layout.fillWidth: true
                visible: text.length > 0
                text: thicknessDialog.prompt.source
                      ? "来源提示  " + thicknessDialog.prompt.source : ""
                color: Theme.textMuted
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontSmall
                wrapMode: Text.WordWrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                TextField {
                    id: thicknessInput
                    objectName: "board3DThicknessInput"
                    Layout.fillWidth: true
                    Layout.preferredHeight: 34
                    placeholderText: "板厚"
                    selectByMouse: true
                    color: Theme.textPrimary
                    placeholderTextColor: Theme.textMuted
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fontBody
                    palette.base: Theme.fieldBg
                    palette.text: Theme.textPrimary
                    palette.highlight: Theme.accentBorder
                    background: Rectangle {
                        color: Theme.fieldBg
                        radius: 4
                        border.width: 1
                        border.color: thicknessInput.activeFocus ? Theme.accent
                                                                 : Theme.controlBorder
                    }
                    onTextChanged: thicknessError.text = ""
                }

                Text {
                    text: "mm"
                    color: Theme.textSecondary
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fontBody
                }
            }

            Text {
                id: thicknessError
                Layout.fillWidth: true
                color: Theme.danger
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontSmall
                visible: text.length > 0
                text: ""
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 4
                spacing: 8

                Item { Layout.fillWidth: true }

                TextButton {
                    objectName: "cancelBoard3DThickness"
                    text: "取消"
                    onClicked: thicknessDialog.reject()
                }

                TextButton {
                    objectName: "previewBoard3DThickness"
                    text: "以 1.6 mm 预览"
                    onClicked: {
                        thicknessDialog.submitting = true;
                        root.workspace.currentSession.submit3DThickness(1.6, true);
                        thicknessDialog.accept();
                    }
                }

                TextButton {
                    objectName: "applyBoard3DThickness"
                    text: "使用输入值"
                    bold: true
                    onClicked: {
                        const text = thicknessInput.text.trim();
                        const value = Number(text);
                        if (text.length === 0 || !isFinite(value) || value <= 0) {
                            thicknessError.text = "请输入有限的、大于 0 的板厚。";
                            thicknessInput.forceActiveFocus();
                            return;
                        }
                        thicknessDialog.submitting = true;
                        root.workspace.currentSession.submit3DThickness(value, false);
                        thicknessDialog.accept();
                    }
                }
            }
        }

        background: Rectangle {
            color: Theme.panelBg
            border.color: Theme.controlBorder
            radius: Theme.radiusLarge
        }

        onOpened: {
            submitting = false;
            const suggested = Number(prompt.suggestedMm);
            thicknessInput.text = isFinite(suggested) && suggested > 0
                                  ? String(suggested) : "1.6";
            thicknessInput.selectAll();
            thicknessInput.forceActiveFocus();
        }
        onRejected: {
            if (!submitting)
                root.workspace.currentSession.cancel3DThicknessPrompt();
            submitting = false;
        }
    }

    Connections {
        target: root.workspace.currentSession
        function onBoard3DChanged() { root.syncThicknessDialog(); }
        function onBoard3DStepExportFinished(key, path, success,
                                             message, byteCount) {
            if (!success)
                root.workspace.showOutput(ProjectWorkspace.LogTab);
        }
        function onProjectChanged() {
            if (!root.workspace.currentSession.board3DThicknessRequired &&
                thicknessDialog.opened)
                thicknessDialog.close();
        }
    }

    Connections {
        target: root.workspace
        function onActiveProjectChanged() { root.syncThicknessDialog(); }
        function onDocumentViewsChanged() { root.syncDocumentViews(); }
        function onDocumentViewFocusRequested() { root.viewFocusRequest += 1; }
    }

    ListModel {
        id: documentViewModel
    }

    Component.onCompleted: root.syncDocumentViews()

    DfmRuleManager {
        id: dfmRuleManager
        session: root.workspace.currentSession
    }

    SplitView {
        anchors.fill: parent
        orientation: Qt.Horizontal

        handle: Rectangle {
            implicitWidth: 5
            implicitHeight: 5
            color: SplitHandle.pressed ? Theme.accent
                                       : (SplitHandle.hovered ? Theme.accentBorder : Theme.chromeLine)
        }

        DockPanel {
            id: projectDock
            objectName: "projectDock"
            visible: root.workspace.leftDockVisible
            SplitView.preferredWidth: Theme.dockWidth
            SplitView.minimumWidth: 236
            SplitView.maximumWidth: Math.min(420, root.width * 0.4)
            SplitView.fillHeight: true

            contentData: LeftDock {
                anchors.fill: parent
                workspace: root.workspace
                onExportBoard3DStepRequested:
                    root.requestStepExport(modelKey)
            }
        }

        Item {
            SplitView.fillWidth: true
            SplitView.fillHeight: true
            SplitView.minimumWidth: 240

            SplitView {
                anchors.fill: parent
                orientation: Qt.Vertical

                handle: Rectangle {
                    implicitWidth: 5
                    implicitHeight: 5
                    color: SplitHandle.pressed ? Theme.accent
                                               : (SplitHandle.hovered ? Theme.accentBorder : Theme.chromeLine)
                }

                Item {
                    SplitView.fillWidth: true
                    SplitView.fillHeight: true
                    SplitView.minimumHeight: 160

                    ColumnLayout {
                        anchors.fill: parent
                        spacing: 0

                        DocumentTabs {
                            Layout.fillWidth: true
                            Layout.preferredHeight: visible ? Theme.dockTabHeight : 0
                            workspace: root.workspace
                        }

                        Item {
                            id: documentArea
                            objectName: "documentArea"
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            clip: true

                            Rectangle {
                                anchors.fill: parent
                                color: root.workspace.projectCount > 1
                                       ? Theme.chromeLine : Theme.windowBg
                            }

                            GridLayout {
                                id: documentViews
                                objectName: "documentViews"
                                anchors.fill: parent
                                columns: root.gridColumns(root.workspace.tileLayout,
                                                          root.documentViewCount)
                                rows: root.gridRows(root.workspace.tileLayout,
                                                    root.documentViewCount)
                                rowSpacing: 1
                                columnSpacing: 1

                                Repeater {
                                    id: documentViewRepeater
                                    objectName: "documentViewRepeater"
                                    model: documentViewModel

                                    delegate: Item {
                                        id: viewHost
                                        required property var modelData
                                        required property int index

                                        readonly property bool viewActive:
                                            root.workspace.activeDocumentViewKey
                                                === modelData.viewKey
                                        readonly property var session:
                                            modelData.session
                                        readonly property int projectIndex:
                                            modelData.projectIndex
                                        readonly property string kind:
                                            modelData.kind
                                        readonly property string viewKey:
                                            modelData.viewKey
                                        readonly property string modelKey:
                                            modelData.modelKey || ""

                                        Layout.fillWidth: true
                                        Layout.fillHeight: true
                                        Layout.minimumWidth: 120
                                        Layout.minimumHeight: 120
                                        Layout.preferredWidth: 1
                                        Layout.preferredHeight: 1

                                        Rectangle {
                                            anchors.fill: parent
                                            color: Theme.windowBg
                                        }

                                        Loader {
                                            id: documentViewLoader
                                            objectName: "documentViewLoader_" + viewHost.viewKey
                                            anchors.fill: parent
                                            sourceComponent: viewHost.kind === "3d"
                                                             ? board3DComponent
                                                             : canvasComponent
                                        }

                                        Component {
                                            id: canvasComponent

                                            CanvasView {
                                                editor: camBar
                                                objectName: "documentView_2d_" + viewHost.projectIndex
                                                session: viewHost.session
                                                viewActive: viewHost.viewActive
                                                focusRequest: root.viewFocusRequest
                                                autoFitOnResize: true
                                                onActivated: {
                                                    root.workspace.activateDocumentView(
                                                        viewHost.viewKey);
                                                }
                                            }
                                        }

                                        Component {
                                            id: board3DComponent

                                            Board3DView {
                                                objectName: "documentView_3d_" + viewHost.viewKey
                                                session: viewHost.session
                                                modelKey: viewHost.modelKey
                                                viewActive: viewHost.viewActive
                                                focusRequest: root.viewFocusRequest
                                                requestedPreset: root.threeDViewPreset
                                                presetRequest: root.threeDViewRequest
                                                autoFitOnResize: true
                                                onActivated: {
                                                    root.workspace.activateDocumentView(
                                                        viewHost.viewKey);
                                                }
                                            }
                                        }

                                        Rectangle {
                                            anchors.fill: parent
                                            visible: viewHost.viewActive
                                                     && root.workspace.documentViews.length > 1
                                            color: "transparent"
                                            border.width: 1
                                            border.color: Theme.accent
                                            z: 100
                                        }
                                    }
                                }
                            }

                            Text {
                                anchors.centerIn: parent
                                visible: root.documentViewCount === 0
                                horizontalAlignment: Text.AlignHCenter
                                text: root.workspace.projectCount === 0
                                      ? "未打开工程"
                                      : "未打开视图\n右键工程节点可打开 2D 视图，点击模型可打开 3D 视图"
                                color: Theme.textMuted
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fontBody
                            }
                        }
                    }
                }

                DockPanel {
                    objectName: "outputDock"
                    visible: root.workspace.outputVisible
                    SplitView.preferredHeight: Math.max(260, Math.min(320, root.height * 0.34))
                    SplitView.minimumHeight: 220
                    SplitView.fillWidth: true

                    contentData: ColumnLayout {
                        anchors.fill: parent
                        spacing: 0

                        PanelTabs {
                            objectName: "outputTabs"
                            Layout.fillWidth: true
                            Layout.preferredHeight: Theme.dockTabHeight
                            tabTitles: ["日志", "检查结果", "外部仿真"]
                            currentIndex: root.workspace.outputTab
                            onTabRequested: function(index) {
                                root.workspace.showOutput(index);
                            }
                        }

                        StackLayout {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            currentIndex: root.workspace.outputTab
                            clip: true

                            Item {
                                LogPanel {
                                    anchors.fill: parent
                                    workspace: root.workspace
                                }
                            }

                            Item {
                                DfmResultsPanel {
                                    objectName: "dfmResults"
                                    anchors.fill: parent
                                    session: root.workspace.currentSession
                                }
                            }

                            ListView {
                                id: externalList
                                clip: true
                                model: root.workspace.currentSession.externalResults
                                ScrollBar.vertical: ScrollBar {}
                                Label {
                                    anchors.centerIn: parent
                                    visible: !externalList.count
                                    text: "当前工程版本暂无外部仿真结果"
                                }
                                delegate: ItemDelegate {
                                    required property int index
                                    required property string modelData
                                    width: externalList.width
                                    contentItem: Label {
                                        text: parent.modelData
                                        textFormat: Text.PlainText
                                        elide: Text.ElideRight
                                    }
                                    onClicked: root.workspace.currentSession.locateExternal(index)
                                }
                            }
                        }
                    }
                }
            }
        }

        DockPanel {
            objectName: "inspectorDock"
            visible: mainMenuBar.inspectorVisible && root.workspace.activeDocumentViewKind === "2d"
            SplitView.preferredWidth: 256
            SplitView.minimumWidth: 212
            SplitView.maximumWidth: Math.min(460, root.width * 0.4)
            SplitView.fillHeight: true
            contentData: SelectionPanel {
                anchors.fill: parent
                onFocusCanvas: camBar.focusCanvas()
                session: root.workspace.currentSession
                onCloseRequested: mainMenuBar.inspectorVisible = false
            }
        }
    }

}
