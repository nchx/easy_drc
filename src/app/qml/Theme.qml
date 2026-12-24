pragma Singleton
import QtQuick

// EasyDRC 壳层设计令牌：颜色、字号、间距只在这里定义。
// 所有面板/按钮/菜单都引用 Theme，避免每个文件各写一套色值。
QtObject {
    // 背景层次 ------------------------------------------------------------
    readonly property color windowBg: "#0e141b"
    readonly property color chromeBg: "#1a2330"
    readonly property color chromeLine: "#263440"
    readonly property color panelBg: "#151f29"
    readonly property color panelBandBg: "#18232d"
    readonly property color panelLine: "#22303b"
    readonly property color fieldBg: "#1b2939"
    readonly property color hoverBg: "#22303d"
    readonly property color selectedBg: "#2b4155"
    readonly property color tabBg: "#2d3e54"
    readonly property color badgeBg: "#22303c"

    // 控件 ------------------------------------------------------------------
    readonly property color checkBg: "#2f6572"
    readonly property color checkBorder: "#57c9da"
    readonly property color checkBorderMuted: "#3f5f6a"
    readonly property color controlBorder: "#31414e"
    readonly property color accent: "#5ac8da"
    readonly property color accentBorder: "#3b6f7d"
    readonly property color success: "#6cc7a8"
    readonly property color danger: "#e06c75"
    readonly property color textOnAccent: "#ffffff"
    readonly property color enabledBg: "#1c3a37"
    readonly property color dfmRed: "#ff858c"
    readonly property color dfmYellow: "#eac372"
    readonly property color dfmGreen: "#6cc7a8"
    readonly property color markerLine: "#ff7259"
    readonly property color markerText: "#ffdf70"
    readonly property color markerLabelBorder: "#162433"
    readonly property color markerLabelBg: "#e6151f29"

    // 文本 ------------------------------------------------------------------
    readonly property color textPrimary: "#e8eef2"
    readonly property color textSecondary: "#a3b1bb"
    readonly property color textMuted: "#778994"
    readonly property color statusText: "#c2ced4"

    // 字体 ------------------------------------------------------------------
    readonly property string fontFamily: "Microsoft YaHei UI"
    readonly property string numberFont: "Consolas"
    readonly property int fontCaption: 12
    readonly property int fontHeading: 16
    readonly property int fontTiny: 10
    readonly property int fontSmall: 11
    readonly property int fontBody: 13
    readonly property int fontTitle: 14

    // 尺寸 ------------------------------------------------------------------
    readonly property int titleBarHeight: 36
    readonly property int statusBarHeight: 26
    readonly property int dockWidth: 268
    readonly property int dockTabHeight: 34
    readonly property int treeRowHeight: 29
    readonly property int layerRowHeight: 31
    readonly property int menuWidth: 214
    readonly property int radius: 4
    readonly property int radiusLarge: 6
}
