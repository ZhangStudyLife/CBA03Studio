#include "style.h"
#include <iostream>

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QPalette dark;
    for (auto role : {QPalette::Text, QPalette::ButtonText, QPalette::WindowText})
        dark.setColor(role, Qt::white);
    dark.setColor(QPalette::Base, Qt::black);
    app.setPalette(dark);
    applyStudioStyle(app);
    QComboBox selector;
    selector.addItem("Classic · 1 Mbit/s");
    QSpinBox node;
    node.setValue(1);
    QPushButton scan("查找节点");
    for (QWidget *control : QList<QWidget *>{&selector, &node, &scan}) {
        control->ensurePolished();
        auto palette = control->palette();
        const auto role = control == &node ? QPalette::Text : QPalette::ButtonText;
        if (palette.color(role).lightness() > 100 || palette.color(QPalette::Base).lightness() < 200) {
            std::cerr << control->metaObject()->className() << " has unreadable light-theme colors\n";
            return 1;
        }
    }
    return 0;
}
