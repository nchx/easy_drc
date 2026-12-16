import QtQuick
import EasyDRC 1.0

Rectangle {
    id: root

    required property ProjectWorkspace workspace
    readonly property ProjectSession session: workspace.currentSession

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
        anchors.right: zoomLabel.left
        anchors.rightMargin: 12
        anchors.verticalCenter: parent.verticalCenter
        text: {
            if (!root.session.hasProject)
                return "未打开工程";
            if (root.session.dfmBusy && root.session.dfmProgress.length > 0)
                return root.session.dfmProgress;
            let text = root.session.stepName + "  ·  " + root.session.visibleObjectCount + " 个对象";
            if (root.session.missingObjectCount > 0)
                text += "  ·  " + root.session.missingObjectCount + " 个显示缺失";
            return text;
        }
        color: Theme.statusText
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fontSmall
        elide: Text.ElideRight
    }

    Text {
        id: zoomLabel
        objectName: "documentZoom"
        anchors.right: parent.right
        anchors.rightMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        text: root.session.hasProject ? root.session.zoomText : ""
        color: Theme.textSecondary
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fontSmall
    }
}
