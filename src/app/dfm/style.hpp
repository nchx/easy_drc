#pragma once
#include <QComboBox>
#include <QHeaderView>
#include <QStyleOptionComboBox>
#include <QStylePainter>
#include <QTableView>

namespace easydrc::app {
// The Windows style can drop the arrow when a combo has a custom background.
class DfmComboBox : public QComboBox {
    void paintEvent(QPaintEvent *) override {
        QStylePainter painter(this);
        QStyleOptionComboBox opt;
        initStyleOption(&opt);
        painter.drawComplexControl(QStyle::CC_ComboBox, opt);
        if (currentIndex() < 0)
            opt.currentText = placeholderText();
        opt.currentText = fontMetrics().elidedText(opt.currentText, Qt::ElideRight, width() - 36);
        painter.drawControl(QStyle::CE_ComboBoxLabel, opt);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(QColor(isEnabled() ? "#c2ced4" : "#778994"), 1.4));
        painter.translate(width() - 14, height() / 2);
        painter.drawPolyline(QPolygonF{{-4, -2}, {0, 2}, {4, -2}});
    }
};

// Match the QML panels in Theme.qml without changing the native shell or other dialogs.
inline QString dfmStyle() {
    return QStringLiteral(R"(
        QDialog#dfmManager, QWidget#dfmBody { background: #151f29; }
        QLabel, QCheckBox { color: #e8eef2; background: transparent; }
        QLabel[muted="true"] { color: #a3b1bb; }
        QLabel[heading="true"] { color: #5ac8da; font-weight: 600; }
        QLabel[title="true"] { color: #e8eef2; font-size: 16px; font-weight: 600; }
        QFrame#category { background: #202e3d; }
        QLabel[category="true"] { color: #c2ced4; font-weight: 600; }
        QFrame#editor, QFrame#attributes { background: #18232d; border: 1px solid #263440; border-radius: 4px; }
        QFrame#attributes QLabel[muted="true"] { color: #c2ced4; }
        QTreeWidget#ruleList { background: #151f29; color: #e8eef2; border: 1px solid #263440;
            border-radius: 4px; outline: none; }
        QTreeWidget#ruleList::item { height: 34px; padding: 0 7px; border-bottom: 1px solid #22303b; }
        QTreeWidget#ruleList::item:hover:!selected { background: #22303d; }
        QTreeWidget#ruleList::item:selected { background: #2b4155; color: #ffffff; }
        QScrollArea#ruleSource { background: #151f29; border: 1px solid #31414e; border-radius: 4px; }
        QWidget#layerChoices { background: #151f29; }
        QWidget#layerChoices QCheckBox {
            padding: 3px 6px; border: 1px solid transparent; border-radius: 3px; spacing: 5px;
        }
        QWidget#layerChoices QCheckBox:checked { background: #1e343d; border-color: #3b6f7d; color: #8bdae5; }
        QWidget#layerChoices QCheckBox:hover { border-color: #57c9da; }
        QWidget#layerChoices QCheckBox[missing="true"] { color: #ff858c; border-color: #b5453f; }
        QPushButton, QComboBox, QLineEdit {
            background: #1b2939; color: #e8eef2; border: 1px solid #31414e;
            border-radius: 4px; min-height: 20px; padding: 2px 7px;
            selection-background-color: #2f6572; selection-color: white;
        }
        QComboBox { padding-right: 20px; }
        QComboBox::drop-down { border: none; width: 19px; }
        QComboBox::down-arrow { image: none; width: 0; height: 0; }
        QPushButton:hover, QComboBox:hover { background: #22303d; border-color: #3b6f7d; }
        QPushButton:pressed { background: #2b4155; }
        QPushButton:focus, QComboBox:focus, QLineEdit:focus { border-color: #57c9da; }
        QPushButton#saveGroup { background: #2f6572; color: white; border-color: #57c9da; }
        QPushButton#saveGroup:hover { background: #357989; }
        QPushButton:disabled, QComboBox:disabled, QLabel:disabled, QLineEdit:disabled, QCheckBox:disabled {
            color: #778994; border-color: #263440;
        }
        QMenu, QComboBox QAbstractItemView {
            background: #1a2330; border: 1px solid #31414e; color: #e8eef2;
            selection-background-color: #2b4155; selection-color: #ffffff; outline: none;
        }
        QMenu::item { padding: 5px 16px; }
        QMenu::item:selected { background: #2b4155; }
        QMenu::separator { height: 1px; background: #324450; margin: 3px 6px; }
        QTableView {
            background: #151f29; alternate-background-color: #18232d;
            color: #e8eef2; border: 1px solid #263440; outline: none;
            selection-background-color: #2b4155; selection-color: white;
        }
        QTableView::item { padding: 0 4px; border-bottom: 1px solid #22303b; }
        QTableView::item:hover:!selected { background: #22303d; }
        QTableView::item:selected { background: #2b4155; color: #ffffff; }
        QHeaderView, QHeaderView::section {
            background: #202e3d; color: #c2ced4; border: none;
        }
        QHeaderView::section { padding: 4px 6px; border-right: 1px solid #31414e; }
        QHeaderView::section:hover { background: #2d3e54; }
        QScrollBar { background: #151f29; border: none; }
        QScrollBar:vertical { width: 10px; }
        QScrollBar:horizontal { height: 10px; }
        QScrollBar::handle { background: #3f5f6a; min-height: 20px; min-width: 20px; border-radius: 4px; }
        QScrollBar::handle:hover { background: #57c9da; }
        QScrollBar::add-line, QScrollBar::sub-line { height: 0; width: 0; }
        QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
    )");
}

inline void setupDfmTable(QTableView *table, int rowHeight) {
    table->verticalHeader()->hide();
    table->verticalHeader()->setMinimumSectionSize(20);
    table->verticalHeader()->setDefaultSectionSize(rowHeight);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setAlternatingRowColors(true);
    table->setShowGrid(false);
    table->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
}
} // namespace easydrc::app
