import QtQuick
import EasyDRC 1.0

Rectangle {
    id: root

    required property ProjectWorkspace workspace
    property var cam: null
    readonly property ProjectSession session: workspace.currentSession
    readonly property string activeViewKind: workspace.activeDocumentViewKind
    readonly property var activeView: {
        const views = root.workspace.documentViews || [];
        const key = root.workspace.activeDocumentViewKey;
        for (let index = 0; index < views.length; ++index) {
            if (views[index].viewKey === key)
                return views[index];
        }
        return null;
    }
    readonly property var activePresentation:
        activeView && activeView.kind === "3d" && activeView.modelKey
        ? session.board3DPresentation(activeView.modelKey) : null
    readonly property var activeModelInfo:
        activeView && activeView.kind === "3d" && activeView.modelKey
        ? session.board3DProperties(activeView.modelKey) : null

    implicitHeight: Theme.statusBarHeight
    color: Theme.chromeBg

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: 1
        color: Theme.chromeLine
    }

    Text {
        id: statusText
        objectName: "documentStatus"
        anchors.left: parent.left
        anchors.leftMargin: 8
        anchors.right: pointerPosition.left
        anchors.rightMargin: 12
        anchors.verticalCenter: parent.verticalCenter
        text: {
            if (!root.session.hasProject)
                return "未打开工程";
            if (root.session.board3DStepExportBusy)
                return root.session.stepName + "  ·  正在导出 STEP 板体…";
            if (root.session.dfmBusy && root.session.dfmProgress.length > 0)
                return root.session.dfmProgress;
            if (root.activeViewKind === "3d") {
                const presentation = root.activePresentation;
                let text = (root.activeView && root.activeView.stepName
                            ? root.activeView.stepName
                            : root.session.stepName) + "  ·  3D";
                if (presentation && presentation.building)
                    text += "  ·  构建中";
                else if (presentation && presentation.state === "error")
                    text += "  ·  失败";
                else if (presentation && presentation.state === "sourceMissing")
                    text += "  ·  来源缺失";
                else if (presentation && presentation.stale)
                    text += "  ·  待更新";
                else if (presentation && presentation.preview)
                    text += "  ·  预览";
                else
                    text += "  ·  就绪";
                const info = root.activeModelInfo;
                if (info && info.brepReady)
                    text += "  ·  OCCT B-Rep";
                else if (info && info.brepPresent)
                    text += "  ·  B-Rep 无效";
                if (info && info.textureDegraded && info.textureStatus)
                    text += "  ·  " + info.textureStatus;
                if (presentation && presentation.error.length > 0)
                    text += "  ·  " + presentation.error;
                else if (presentation && presentation.status.length > 0 &&
                         presentation.status !== "就绪") {
                    const detail = presentation.status.startsWith("预览 · ")
                            ? presentation.status.slice(5)
                            : presentation.status;
                    if (detail.length > 0 && detail !== "预览")
                        text += "  ·  " + detail;
                }
                return text;
            }
            if (root.cam && root.cam.visible && (root.cam.message || root.cam.tool !== "browse"))
                return (root.session.pickedCount ? "已选 " + root.session.pickedCount + " 项    " : "") + root.cam.hint;
            let text = root.session.stepName + "  ·  " + root.session.visibleObjectCount + " 个对象";
            if (root.session.missingObjectCount > 0)
                text += "  ·  " + root.session.missingObjectCount + " 个显示缺失";
            return text;
        }
        color: root.cam && root.cam.message ? Theme.dfmRed : Theme.statusText
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fontSmall
        elide: Text.ElideRight
    }

    Text {
        id: pointerPosition
        objectName: "camCoordinates"
        anchors.right: zoomLabel.left
        anchors.rightMargin: 20
        anchors.verticalCenter: parent.verticalCenter
        text: root.cam && root.cam.visible ? root.cam.coordinates : ""
        color: Theme.accent
        font.family: Theme.numberFont
        font.pixelSize: Theme.fontCaption
    }
    Text {
        id: zoomLabel
        objectName: "documentZoom"
        anchors.right: parent.right
        anchors.rightMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        text: {
            if (!root.session.hasProject)
                return "";
            if (root.activeViewKind === "3d") {
                if (!root.activePresentation || !root.activePresentation.ready)
                    return "F 适配 · 1 顶视 · 2 底视";
                const info = root.activeModelInfo;
                const thickness = Number(info && info.thicknessMm);
                let triangleValue;
                if (info && info.triangleCount !== undefined)
                    triangleValue = Number(info.triangleCount);
                else if (info && info.indices !== undefined)
                    triangleValue = Number(info.indices) / 3;
                else if (info && info.triangles !== undefined)
                    triangleValue = Number(info.triangles);
                let text = "";
                if (isFinite(thickness) && thickness > 0)
                    text = thickness.toFixed(5).replace(/0+$/, "").replace(/\.$/, "") + " mm";
                if (isFinite(triangleValue) && triangleValue > 0)
                    text += (text.length > 0 ? "  ·  " : "") + Math.round(triangleValue) + " 三角形";
                return text.length > 0 ? text : "F 适配 · 1 顶视 · 2 底视";
            }
            return root.session.zoomText;
        }
        color: Theme.textSecondary
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fontSmall
    }
}
