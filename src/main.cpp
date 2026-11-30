#include "style.h"
#include "window.h"
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    app.setApplicationName("CBA03 Studio");
    applyStudioStyle(app);
    Window w;
    w.show();
    return app.exec();
}
