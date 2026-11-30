#include "style.h"
#include "version.h"
#include "window.h"
#include <windows.h>

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    const bool selfTest = app.arguments().contains("--self-test");
    if (selfTest) {
        QStandardPaths::setTestModeEnabled(true);
    } else {
        CreateMutexW(nullptr, FALSE, L"CBA03Studio.Gui");
        QNetworkProxyFactory::setUseSystemConfiguration(true);
    }
    app.setApplicationName("CBA03 Studio");
    app.setOrganizationName("ZhangStudyLife");
    app.setApplicationVersion(STUDIO_VERSION);
    app.setWindowIcon(QIcon(":/assets/studio.ico"));
    applyStudioStyle(app);
    Window w(selfTest);
    w.show();
    if (selfTest)
        QTimer::singleShot(0, &w, [&] { app.exit(w.isVisible() ? 0 : 1); });
    return app.exec();
}
