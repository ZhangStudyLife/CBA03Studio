#include "window.h"
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    app.setApplicationName("CBA03 Studio");
    app.setFont(QFont("Microsoft YaHei UI", 9));
    app.styleHints()->setColorScheme(Qt::ColorScheme::Light);
    app.setStyle("Fusion");
    QPalette paper = app.style()->standardPalette();
    for (auto role : {QPalette::Text, QPalette::ButtonText, QPalette::WindowText})
        paper.setColor(role, QColor("#161616"));
    paper.setColor(QPalette::Base, Qt::white);
    paper.setColor(QPalette::Highlight, QColor("#313131"));
    paper.setColor(QPalette::HighlightedText, Qt::white);
    app.setPalette(paper);
    app.setStyleSheet(R"(
        QMainWindow,QWidget#page {background:#f7f7f7;color:#161616;}
        QLabel,QPushButton,QCheckBox,QComboBox,QLineEdit,QSpinBox,QDoubleSpinBox,QTableWidget,QPlainTextEdit,QHeaderView {color:#161616;}
        QTabWidget::pane {border:1px solid #dfdfdf;background:white;}
        QTabBar::tab {background:#ededed;border:0;padding:9px 22px;color:#5e5e5e;}
        QTabBar::tab:selected {background:#fff;color:#161616;border-bottom:3px solid #161616;}
        QPushButton {background:#ffffff;border:1px solid #c9c9c9;border-radius:2px;padding:6px 12px;}
        QPushButton:hover {background:#eeeeee;} QPushButton:disabled {color:#888888;background:#f3f3f3;}
        QPushButton#connect {background:#202020;color:white;font-weight:600;}
        QPushButton#estop:disabled {background:#f1e8e8;color:#8f6769;} QPushButton#estop:enabled {background:#a62b34;color:white;font-weight:600;}
        QGroupBox {border:1px solid #dfdfdf;border-radius:1px;background:white;margin-top:12px;padding:10px;}
        QGroupBox::title {subcontrol-origin:margin;left:10px;color:#272727;padding:0 5px;}
        QComboBox,QLineEdit,QSpinBox,QDoubleSpinBox {background:white;border:1px solid #c9c9c9;border-radius:3px;padding:4px;}
        QTableWidget,QPlainTextEdit {background:#fff;alternate-background-color:#f7f7f7;border:1px solid #dfdfdf;}
        QHeaderView::section {background:#f3f3f3;border:0;border-right:1px solid white;padding:5px;}
    )");
    Window w;
    w.show();
    return app.exec();
}
