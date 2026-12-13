import QtQuick
import QtQuick.Controls
import EasyDRC 1.0
import "../components"

Rectangle {
    id: root
    required property ProjectWorkspace workspace
    color: Theme.panelBg

    ScrollView {
        id: scroll
        anchors.fill: parent
        contentWidth: availableWidth
        clip: true

        TextArea {
            id: output
            text: root.workspace.logText
            placeholderText: "暂无日志"
            textFormat: TextEdit.PlainText
            wrapMode: TextEdit.Wrap
            readOnly: true
            selectByMouse: true
            padding: 10
            color: Theme.textSecondary
            placeholderTextColor: Theme.textMuted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontSmall + 1
            background: null

            onTextChanged: Qt.callLater(scroll.followOutput)
        }

        function followOutput() {
            contentItem.contentY = Math.max(0, contentHeight - height);
        }
    }
}
