import QtQuick
import QtQuick.Controls
import EasyDRC 1.0

// 应用统一菜单外观，仅内容项由调用方提供。
Menu {
    width: Theme.menuWidth
    palette.window: Theme.chromeBg
    palette.windowText: Theme.textPrimary
    palette.base: Theme.panelBg
    palette.text: Theme.textPrimary
    palette.button: Theme.fieldBg
    palette.buttonText: Theme.textPrimary
    palette.highlight: Theme.selectedBg
    palette.highlightedText: Theme.textPrimary
    palette.light: Theme.selectedBg
    palette.midlight: Theme.hoverBg
    palette.mid: Theme.controlBorder
    palette.dark: Theme.chromeLine
}
