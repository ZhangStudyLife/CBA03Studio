#include "style.h"
#include "version.h"
#include "window.h"
#include <windows.h>
int main(int argc, char **argv) {
    CreateMutexW(nullptr, FALSE, L"CBA03Studio.Gui");
    QApplication app(argc, argv);
    app.setApplicationName("CBA03 Studio");
    app.setOrganizationName("ZhangStudyLife");
    app.setApplicationVersion(STUDIO_VERSION);
    app.setWindowIcon(QIcon(":/assets/studio.ico"));
    QNetworkProxyFactory::setUseSystemConfiguration(true);
    applyStudioStyle(app);
    Window w;
    w.show();
    return app.exec();
}
