#include "style.h"

void applyStudioStyle(QApplication &app) {
    Q_INIT_RESOURCE(studio_controls);
    app.setStyle("Fusion");
    app.styleHints()->setColorScheme(Qt::ColorScheme::Light);
    app.setFont(QFont("Microsoft YaHei UI", 10));
    QPalette paper = app.style()->standardPalette();
    paper.setColor(QPalette::Window, QColor("#f2f5f6"));
    paper.setColor(QPalette::Base, Qt::white);
    paper.setColor(QPalette::Button, Qt::white);
    for (auto role : {QPalette::Text, QPalette::ButtonText, QPalette::WindowText})
        paper.setColor(role, QColor("#182e35"));
    paper.setColor(QPalette::Highlight, QColor("#086b60"));
    paper.setColor(QPalette::HighlightedText, Qt::white);
    app.setPalette(paper);
    app.setStyleSheet(R"(
        QWidget#page, QScrollArea {background:#f2f5f6;border:0;}
        QWidget#rail {background:#142e35;}
        QLabel#brand {color:#f3faf8;font:600 19px "Segoe UI";}
        QLabel#railVersion {color:#adc2c4;font:12px "Segoe UI";}
        QListWidget#navigation {background:transparent;border:0;outline:0;}
        QListWidget#navigation::item {padding:0 10px;margin:2px 0;color:#cad9da;border:1px solid transparent;border-radius:7px;}
        QListWidget#navigation::item:hover {background:#21424a;color:white;}
        QListWidget#navigation::item:selected {background:#23574f;color:white;}
        QListWidget#navigation::item:focus {border-color:#8bcfc0;}
        QLabel#heading {font-size:23px;font-weight:600;color:#162e34;}
        QLabel#status {background:#e2e9e9;color:#41565a;padding:4px 10px;border-radius:9px;font-weight:600;}
        QLabel#status[tone="online"] {background:#d9eee7;color:#15624f;}
        QLabel#status[tone="warning"] {background:#fff0cc;color:#7a4a08;}
        QLabel#muted,QLabel#notice,QLabel#metricLabel {color:#52696e;}
        QLabel#notice {padding:3px 0;}
        QLabel#metricValue {font:600 23px "Segoe UI";color:#17383e;}
        QFrame#toolbar,QFrame#metric,QFrame#chart,QGroupBox {
            background:white;border:1px solid #d5e1e1;border-radius:9px;}
        QGroupBox {padding:29px 9px 9px 9px;font-weight:600;}
        QGroupBox::title {subcontrol-origin:padding;subcontrol-position:top left;left:14px;top:9px;color:#234349;}
        QPushButton {color:#25444a;background:white;border:1px solid #bacdcd;border-radius:6px;padding:5px 12px;min-height:18px;}
        QPushButton:hover {background:#eef7f4;border-color:#81a9a2;}
        QPushButton:pressed {background:#d4e8e2;border-color:#477f75;}
        QToolButton[checkable="true"] {color:#28574f;background:transparent;border:1px solid transparent;border-radius:5px;padding:6px 8px;}
        QToolButton[checkable="true"]:hover {background:#e3efeb;}
        QToolButton[checkable="true"]:focus {border-color:#409989;}
        QToolButton[checkable="true"]:pressed {background:#d4e8e2;}
        QPushButton#primary {background:#086b60;color:white;border-color:#086b60;font-weight:600;}
        QPushButton#primary:hover {background:#075e55;border-color:#075e55;}
        QPushButton#primary:pressed {background:#064b44;}
        QPushButton#estop {color:#923a39;background:#fff1ef;border-color:#ddaaa6;font-weight:600;}
        QPushButton#estop:hover {background:#fbe0dc;}
        QPushButton#estop:pressed {background:#f4c8c3;}
        QPushButton:disabled,QPushButton#primary:disabled,QPushButton#estop:disabled {
            color:#748486;background:#edf1f1;border-color:#dbe3e3;}
        QPushButton:focus,QPushButton#primary:focus,QPushButton#estop:focus,
        QComboBox:focus,QLineEdit:focus,QSpinBox:focus,QDoubleSpinBox:focus {border:2px solid #409989;}
        QComboBox,QLineEdit,QSpinBox,QDoubleSpinBox {background:#fbfdfd;border:1px solid #bececf;border-radius:5px;padding:4px 7px;min-height:18px;}
        QComboBox:hover,QLineEdit:hover,QSpinBox:hover,QDoubleSpinBox:hover {border-color:#83a6a2;}
        QComboBox:disabled,QLineEdit:disabled,QSpinBox:disabled,QDoubleSpinBox:disabled {background:#edf1f1;color:#748486;}
        QComboBox::drop-down {width:22px;border:0;background:transparent;}
        QComboBox::down-arrow,QSpinBox::down-arrow,QDoubleSpinBox::down-arrow {image:url(:/assets/down.xpm);width:9px;height:6px;}
        QSpinBox::up-arrow,QDoubleSpinBox::up-arrow {image:url(:/assets/up.xpm);width:9px;height:6px;}
        QSpinBox::up-button,QDoubleSpinBox::up-button,QSpinBox::down-button,QDoubleSpinBox::down-button {
            width:20px;border:0;background:transparent;}
        QSpinBox::up-button:hover,QDoubleSpinBox::up-button:hover,QSpinBox::down-button:hover,QDoubleSpinBox::down-button:hover {
            background:#e3efeb;border-radius:3px;}
        QComboBox QAbstractItemView {background:white;selection-background-color:#d7ebe5;selection-color:#103e36;}
        QTableWidget,QPlainTextEdit {background:white;alternate-background-color:#f6f9f9;border:1px solid #d5e1e1;
            border-radius:7px;selection-background-color:#d8eee7;selection-color:#123f36;}
        QTableWidget::item {padding:3px;}
        QHeaderView::section {background:#e9f0f0;color:#405b60;border:0;border-bottom:1px solid #cfdddd;padding:7px;}
        QCheckBox {spacing:7px;}
        QToolTip {background:#17373c;color:white;border:0;padding:4px;}
    )");
}
