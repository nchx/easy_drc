import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick3D
import EasyDRC 1.0
import "../components"

FocusScope {
    id: view

    required property ProjectSession session
    required property string modelKey
    property bool viewActive: false
    property int focusRequest: 0
    property string requestedPreset: "oblique"
    property int presetRequest: 0
    property bool autoFitOnResize: true

    signal activated()

    readonly property var presentation:
        session.board3DPresentation(modelKey)
    readonly property bool ready: presentation !== null
                                  && presentation.ready
                                  && boardModel.geometry !== null
    readonly property bool topTexturedSurface:
        presentation !== null && presentation.topTextureAvailable
    readonly property bool bottomTexturedSurface:
        presentation !== null && presentation.bottomTextureAvailable
    readonly property var materialList: {
        const geometry = presentation ? presentation.geometry : null;
        const roles = geometry ? geometry.materialRoles : [];
        const result = [];
        for (let index = 0; index < roles.length; ++index)
            result.push(materialForRole(roles[index]));
        return result;
    }

    property real yaw: 35
    property real pitch: 35
    property real cameraDistance: 100
    property vector3d cameraTarget: Qt.vector3d(0, 0, 0)
    property bool followingFit: true

    clip: true
    focus: viewActive

    function materialForRole(role) {
        if (role === "top")
            return topMaterial;
        if (role === "bottom")
            return bottomMaterial;
        if (role === "hole-wall")
            return holeWallMaterial;
        return outerWallMaterial;
    }

    function meshCenter() {
        const geometry = view.presentation ? view.presentation.geometry : null;
        if (!geometry)
            return Qt.vector3d(0, 0, 0);
        const minimum = geometry.meshBoundsMin;
        const maximum = geometry.meshBoundsMax;
        return Qt.vector3d((minimum.x + maximum.x) / 2,
                           (minimum.z + maximum.z) / 2,
                           -(minimum.y + maximum.y) / 2);
    }

    function meshExtents() {
        const geometry = view.presentation ? view.presentation.geometry : null;
        if (!geometry)
            return Qt.vector3d(1, 1, 1);
        const minimum = geometry.meshBoundsMin;
        const maximum = geometry.meshBoundsMax;
        return Qt.vector3d(Math.max(0.001, maximum.x - minimum.x),
                           Math.max(0.001, maximum.z - minimum.z),
                           Math.max(0.001, maximum.y - minimum.y));
    }

    function updateCamera() {
        const yawRadians = yaw * Math.PI / 180;
        const pitchRadians = pitch * Math.PI / 180;
        const direction = Qt.vector3d(Math.sin(yawRadians) * Math.cos(pitchRadians),
                                      Math.sin(pitchRadians),
                                      Math.cos(yawRadians) * Math.cos(pitchRadians));
        camera.position = cameraTarget.plus(direction.times(cameraDistance));
        camera.lookAt(cameraTarget);
        camera.clipNear = Math.max(0.01, cameraDistance / 200);
        camera.clipFar = Math.max(100, cameraDistance * 30);
    }

    function saveCamera() {
        if (!presentation)
            return;
        presentation.cameraState = {
            "yaw": yaw,
            "pitch": pitch,
            "distance": cameraDistance,
            "target": {
                "x": cameraTarget.x,
                "y": cameraTarget.y,
                "z": cameraTarget.z
            },
            "followingFit": followingFit
        };
    }

    function restoreOrFitCamera() {
        if (!ready)
            return;
        const state = presentation ? presentation.cameraState : null;
        // Automatic fit is tied to the current geometry. Only a user-adjusted
        // camera (followingFit === false) is restored verbatim after a rebuild.
        if (state && state.followingFit === false &&
                isFinite(state.yaw) && isFinite(state.pitch) &&
                isFinite(state.distance) && state.distance > 0 &&
                state.target && isFinite(state.target.x) &&
                isFinite(state.target.y) && isFinite(state.target.z)) {
            yaw = Number(state.yaw);
            pitch = Number(state.pitch);
            cameraDistance = Number(state.distance);
            cameraTarget = Qt.vector3d(state.target.x, state.target.y,
                                       state.target.z);
            followingFit = state.followingFit !== false;
            updateCamera();
        } else {
            fit();
        }
    }

    function fit() {
        if (!ready)
            return;
        const extents = meshExtents();
        const verticalFov = camera.fieldOfView * Math.PI / 180;
        const aspect = Math.max(0.25, width / Math.max(1, height));
        const horizontalFov = 2 * Math.atan(Math.tan(verticalFov / 2) * aspect);
        const horizontal = Math.max(extents.x, extents.z);
        const vertical = Math.max(extents.z, extents.y);
        const horizontalDistance = horizontal / (2 * Math.tan(horizontalFov / 2));
        const verticalDistance = vertical / (2 * Math.tan(verticalFov / 2));
        cameraTarget = meshCenter();
        cameraDistance = Math.max(0.1, Math.max(horizontalDistance, verticalDistance) * 1.35);
        followingFit = true;
        updateCamera();
        saveCamera();
    }

    function applyPreset(name) {
        const preset = String(name).toLowerCase();
        if (preset === "top") {
            yaw = 0;
            pitch = 89;
        } else if (preset === "bottom") {
            yaw = 0;
            pitch = -89;
        } else {
            yaw = 35;
            pitch = 35;
        }
        fit();
    }

    function applyRequestedPreset() {
        if (!view.viewActive)
            return false;
        applyPreset(view.requestedPreset);
        return true;
    }

    function rotateBy(deltaYaw, deltaPitch) {
        yaw += deltaYaw;
        pitch = Math.max(-89, Math.min(89, pitch + deltaPitch));
        followingFit = false;
        updateCamera();
        saveCamera();
    }

    function panBy(deltaX, deltaY) {
        const yawRadians = yaw * Math.PI / 180;
        const pitchRadians = pitch * Math.PI / 180;
        const right = Qt.vector3d(Math.cos(yawRadians), 0, -Math.sin(yawRadians));
        const up = Qt.vector3d(-Math.sin(yawRadians) * Math.sin(pitchRadians),
                               Math.cos(pitchRadians),
                               -Math.cos(yawRadians) * Math.sin(pitchRadians));
        cameraTarget = cameraTarget.plus(right.times(-deltaX)).plus(up.times(deltaY));
        followingFit = false;
        updateCamera();
        saveCamera();
    }

    function zoomBy(factor) {
        if (!isFinite(factor) || factor <= 0)
            return;
        cameraTarget = meshCenter();
        cameraDistance = Math.max(0.1, cameraDistance * factor);
        followingFit = false;
        updateCamera();
        saveCamera();
    }

    Component.onCompleted: {
        Qt.callLater(restoreOrFitCamera);
    }
    onReadyChanged: {
        if (ready)
            Qt.callLater(restoreOrFitCamera);
    }

    onViewActiveChanged: {
        if (viewActive)
            forceActiveFocus();
    }
    onFocusRequestChanged: {
        if (viewActive)
            forceActiveFocus();
    }
    onPresetRequestChanged: {
        if (viewActive && ready)
            Qt.callLater(applyRequestedPreset);
    }
    onWidthChanged: {
        if (autoFitOnResize && followingFit && ready)
            Qt.callLater(fit);
    }
    onHeightChanged: {
        if (autoFitOnResize && followingFit && ready)
            Qt.callLater(fit);
    }

    Connections {
        target: view.presentation
        function onGeometryChanged() {
            if (view.ready)
                Qt.callLater(view.restoreOrFitCamera);
        }
    }

    Keys.onPressed: function(event) {
        if (event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier))
            return;
        view.activated();
        if (event.key === Qt.Key_F) {
            view.fit();
            event.accepted = true;
        } else if (event.key === Qt.Key_Home) {
            view.applyPreset("oblique");
            event.accepted = true;
        } else if (event.key === Qt.Key_1) {
            view.applyPreset("top");
            event.accepted = true;
        } else if (event.key === Qt.Key_2) {
            view.applyPreset("bottom");
            event.accepted = true;
        } else if (event.key === Qt.Key_Left || event.key === Qt.Key_Right ||
                   event.key === Qt.Key_Up || event.key === Qt.Key_Down) {
            const amount = event.modifiers & Qt.ShiftModifier ? 10 : 3;
            if (event.key === Qt.Key_Left)
                event.modifiers & Qt.ShiftModifier ? view.panBy(amount, 0)
                                                   : view.rotateBy(-amount, 0);
            else if (event.key === Qt.Key_Right)
                event.modifiers & Qt.ShiftModifier ? view.panBy(-amount, 0)
                                                   : view.rotateBy(amount, 0);
            else if (event.key === Qt.Key_Up)
                event.modifiers & Qt.ShiftModifier ? view.panBy(0, amount)
                                                   : view.rotateBy(0, amount);
            else
                event.modifiers & Qt.ShiftModifier ? view.panBy(0, -amount)
                                                   : view.rotateBy(0, -amount);
            event.accepted = true;
        }
    }

    Rectangle {
        anchors.fill: parent
        color: Theme.windowBg
    }

    View3D {
        id: view3d
        objectName: "board3DViewport"
        anchors.fill: parent
        renderMode: View3D.Offscreen

        environment: SceneEnvironment {
            clearColor: "#101922"
            backgroundMode: SceneEnvironment.Color
            antialiasingMode: SceneEnvironment.MSAA
            antialiasingQuality: SceneEnvironment.High
        }

        PerspectiveCamera {
            id: camera
            fieldOfView: 38
            clipNear: 0.1
            clipFar: 100000
        }

        DirectionalLight {
            eulerRotation: Qt.vector3d(-48, -32, 0)
            brightness: 1.35
            ambientColor: "#5c7787"
        }

        DirectionalLight {
            eulerRotation: Qt.vector3d(38, 142, 0)
            brightness: 0.55
            color: "#a9d9e4"
        }

        Node {
            id: boardRoot
            eulerRotation.x: -90

            Model {
                id: boardModel
                objectName: "board3DModel"
                geometry: view.presentation ? view.presentation.geometry : null
                materials: view.materialList
                visible: geometry !== null

                Texture {
                    id: topSurfaceTexture
                    objectName: "board3DTopTexture"
                    textureData: view.presentation ? view.presentation.topTextureData : null
                    autoOrientation: false
                    generateMipmaps: true
                    magFilter: Texture.Linear
                    minFilter: Texture.Linear
                    mipFilter: Texture.Linear
                    tilingModeHorizontal: Texture.ClampToEdge
                    tilingModeVertical: Texture.ClampToEdge
                    flipV: false
                }

                Texture {
                    id: bottomSurfaceTexture
                    objectName: "board3DBottomTexture"
                    textureData: view.presentation ? view.presentation.bottomTextureData : null
                    autoOrientation: false
                    generateMipmaps: true
                    magFilter: Texture.Linear
                    minFilter: Texture.Linear
                    mipFilter: Texture.Linear
                    tilingModeHorizontal: Texture.ClampToEdge
                    tilingModeVertical: Texture.ClampToEdge
                    flipV: false
                }

                PrincipledMaterial {
                    id: topMaterial
                    baseColor: view.topTexturedSurface ? "#ffffff" : "#4f8b78"
                    baseColorMap: view.topTexturedSurface ? topSurfaceTexture : null
                    alphaMode: PrincipledMaterial.Opaque
                    metalness: view.topTexturedSurface ? 0.18 : 0.08
                    roughness: view.topTexturedSurface ? 0.44 : 0.52
                }
                PrincipledMaterial {
                    id: bottomMaterial
                    baseColor: view.bottomTexturedSurface ? "#ffffff" : "#3f7568"
                    baseColorMap: view.bottomTexturedSurface ? bottomSurfaceTexture : null
                    alphaMode: PrincipledMaterial.Opaque
                    metalness: view.bottomTexturedSurface ? 0.18 : 0.08
                    roughness: view.bottomTexturedSurface ? 0.47 : 0.58
                }
                PrincipledMaterial {
                    id: outerWallMaterial
                    baseColor: "#8d7d52"
                    metalness: 0.16
                    roughness: 0.46
                }
                PrincipledMaterial {
                    id: holeWallMaterial
                    baseColor: "#776844"
                    metalness: 0.2
                    roughness: 0.5
                }
            }
        }
    }

    MouseArea {
        id: cameraInput
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton | Qt.MiddleButton
        hoverEnabled: true
        cursorShape: dragMode === "rotate" ? Qt.ClosedHandCursor
                                            : (dragMode === "pan" ? Qt.SizeAllCursor : Qt.ArrowCursor)

        property point lastPoint
        property string dragMode: ""

        onPressed: function(mouse) {
            view.activated();
            view.forceActiveFocus();
            lastPoint = Qt.point(mouse.x, mouse.y);
            dragMode = (mouse.button === Qt.MiddleButton ||
                        (mouse.button === Qt.LeftButton && (mouse.modifiers & Qt.ShiftModifier)))
                       ? "pan" : "rotate";
        }
        onReleased: dragMode = ""
        onPositionChanged: function(mouse) {
            const deltaX = mouse.x - lastPoint.x;
            const deltaY = mouse.y - lastPoint.y;
            if (dragMode === "pan") {
                const scale = view.cameraDistance * Math.tan(camera.fieldOfView * Math.PI / 360)
                              * 2 / Math.max(1, view.height);
                view.panBy(deltaX * scale, -deltaY * scale);
            } else if (dragMode === "rotate") {
                view.rotateBy(-deltaX * 0.35, -deltaY * 0.35);
            }
            lastPoint = Qt.point(mouse.x, mouse.y);
        }
        onWheel: function(wheel) {
            view.activated();
            view.zoomBy(Math.pow(0.86, wheel.angleDelta.y / 120));
            wheel.accepted = true;
        }
        onDoubleClicked: {
            view.activated();
            view.fit();
        }
    }

    Item {
        anchors.fill: parent
        visible: !view.ready
        z: 8

        Rectangle {
            anchors.centerIn: parent
            width: Math.min(430, parent.width - 40)
            height: messageColumn.implicitHeight + 32
            radius: Theme.radiusLarge
            color: "#e6192834"
            border.color: view.presentation
                          && view.presentation.state === "error"
                          ? Theme.danger : Theme.controlBorder

            ColumnLayout {
                id: messageColumn
                anchors.centerIn: parent
                width: parent.width - 36
                spacing: 8

                BusyIndicator {
                    Layout.alignment: Qt.AlignHCenter
                    running: view.presentation !== null && view.presentation.building
                    visible: running
                    palette.accent: Theme.accent
                }

                Text {
                    Layout.fillWidth: true
                    text: {
                        if (view.presentation && view.presentation.error.length > 0)
                            return view.presentation.error;
                        if (view.presentation && view.presentation.status.length > 0)
                            return view.presentation.status;
                        return "正在准备 3D 模型…";
                    }
                    color: view.presentation && view.presentation.state === "error"
                           ? Theme.danger : Theme.textPrimary
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fontBody
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                }

                Text {
                    Layout.fillWidth: true
                    visible: !view.presentation || view.presentation.state !== "error"
                    text: "构建在后台进行，可继续查看 2D 或其他视图。"
                    color: Theme.textMuted
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fontSmall
                    horizontalAlignment: Text.AlignHCenter
                }
            }
        }
    }

    Rectangle {
        id: captionPanel
        objectName: "board3DCaptionPanel"
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.topMargin: 12
        anchors.leftMargin: 12
        width: Math.min(caption.implicitWidth + 18,
                        Math.max(120, toolbar.x - 24))
        height: caption.implicitHeight + 10
        radius: Theme.radius
        color: "#d9111a24"
        border.width: 1
        border.color: view.viewActive ? Theme.accentBorder
                                      : Theme.controlBorder
        z: 20

        Text {
            id: caption
            objectName: "board3DCaptionText"
            anchors.fill: parent
            anchors.leftMargin: 9
            anchors.rightMargin: 9
            verticalAlignment: Text.AlignVCenter
            text: view.session.jobName + " · 3D · "
                  + (view.presentation ? view.presentation.stepName : modelKey)
                  + (view.presentation && view.presentation.status.length > 0
                     ? " · " + view.presentation.status : "")
            color: view.viewActive ? Theme.textPrimary
                                   : Theme.textSecondary
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontBody
            font.hintingPreference: Font.PreferFullHinting
            renderType: Text.NativeRendering
            elide: Text.ElideRight
        }
    }

    Flow {
        id: toolbar
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.topMargin: 10
        anchors.rightMargin: 10
        spacing: 5
        layoutDirection: Qt.RightToLeft
        z: 20

        ToolbarButton {
            objectName: "board3DFit"
            text: "适配"
            onClicked: {
                view.activated();
                view.fit();
            }
        }
        ToolbarButton {
            objectName: "board3DTop"
            text: "顶视"
            onClicked: {
                view.activated();
                view.applyPreset("top");
            }
        }
        ToolbarButton {
            objectName: "board3DBottom"
            text: "底视"
            onClicked: {
                view.activated();
                view.applyPreset("bottom");
            }
        }
        ToolbarButton {
            objectName: "board3DOblique"
            text: "斜视"
            onClicked: {
                view.activated();
                view.applyPreset("oblique");
            }
        }
    }

    Rectangle {
        objectName: "board3DHintPanel"
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.rightMargin: 10
        anchors.bottomMargin: 10
        width: Math.min(hint.implicitWidth + 16, Math.max(120, view.width - 20))
        height: hint.implicitHeight + 8
        radius: Theme.radius
        color: "#b30e141b"
        border.width: 1
        border.color: Theme.controlBorder
        z: 20

        Text {
            id: hint
            objectName: "board3DHintText"
            anchors.fill: parent
            anchors.leftMargin: 8
            anchors.rightMargin: 8
            verticalAlignment: Text.AlignVCenter
            text: "左键旋转 · 中键/Shift+左键平移 · 滚轮缩放 · F 适配 · 1 顶视 · 2 底视"
            color: Theme.textSecondary
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontSmall
            font.hintingPreference: Font.PreferFullHinting
            renderType: Text.NativeRendering
            elide: Text.ElideRight
        }
    }

}
