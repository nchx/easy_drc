import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import EasyDRC 1.0
import "shell"
import "panels"
import "components"
import "features/dfm"

// EasyDRC 的纯 QML 应用根窗口。业务状态由 ProjectWorkspace/ProjectSession 提供。
ApplicationWindow {
    id: root

    required property ProjectWorkspace workspace

    function openMenu(name) {
        return mainMenuBar ? mainMenuBar.openMenu(name) : false;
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
    title: workspace.currentSession.hasProject
           ? workspace.currentSession.documentTitle + " - EasyDRC"
           : "EasyDRC"

    menuBar: MainMenuBar {
        id: mainMenuBar
        workspace: root.workspace
        onOpenDirectoryRequested: openDirectoryDialog.open()
        onOpenArchiveRequested: openArchiveDialog.open()
        onAboutRequested: aboutDialog.open()
        onManageDfmRequested: root.openDfmManager()
    }

    footer: StatusBar {
        workspace: root.workspace
    }

    Shortcut {
        sequence: "Esc"
        enabled: root.workspace.currentSession.hasMarker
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
                                columns: root.workspace.projectCount <= 1 ? 1
                                         : (root.workspace.projectCount <= 4 ? 2 : 3)
                                rowSpacing: 1
                                columnSpacing: 1

                                Repeater {
                                    id: documentViewRepeater
                                    objectName: "documentViewRepeater"
                                    model: root.workspace.projects

                                    delegate: Item {
                                        id: viewHost
                                        required property var modelData
                                        required property int index

                                        readonly property bool viewActive:
                                            index === root.workspace.activeIndex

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

                                        CanvasView {
                                            objectName: "documentView_" + viewHost.index
                                            anchors.fill: parent
                                            session: root.workspace.sessionAt(viewHost.index)
                                            viewActive: viewHost.viewActive
                                            autoFitOnResize: true
                                            onActivated: root.workspace.activateProject(viewHost.index)
                                        }

                                        Rectangle {
                                            anchors.fill: parent
                                            visible: viewHost.viewActive
                                                     && root.workspace.projectCount > 1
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
                                visible: !root.workspace.currentSession.hasProject
                                text: "未打开工程"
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
                            tabTitles: ["日志", "检查结果"]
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
                        }
                    }
                }
            }
        }
    }

}
