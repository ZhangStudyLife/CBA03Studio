#include "style.h"
#include "version.h"
#include "window.h"
#include <windows.h>
#include <cstdio>
#include <optional>
#include <vector>

namespace {
// A native session may stay open for hours. Forward its pipes without keeping CPython resident.
// Help, invalid arguments and the vendor CLI continue through the Python command parser.
std::optional<int> nativeSession(const QStringList &args) {
    if (!args.contains("session"))
        return {};
    QCommandLineParser parser;
    parser.addOption({"can-id", {}, "node", "1"});
    parser.addOption({"rate", {}, "bitrate", "1000000"});
    parser.addOption({"mode", {}, "mode", "auto-app"});
    if (!parser.parse(QCoreApplication::arguments()) || parser.positionalArguments() != QStringList{"session"})
        return {};
    auto mode = parser.value("mode");
    int node = parser.value("can-id").toInt(), rate = parser.value("rate").toInt();
    if (node < 1 || node > 127 || rate <= 0 || !QStringList{"auto-app", "auto-legacy", "boot", "scan"}.contains(mode))
        return {};
    const int data = rate > 1000000 && mode != "boot" ? rate : 0;
    const int nominal = mode == "boot" ? 500000 : data ? 1000000 : rate;
    QProcess link;
    link.setInputChannelMode(QProcess::ForwardedInputChannel);
    link.setProcessChannelMode(QProcess::ForwardedChannels);
    link.start(QCoreApplication::applicationDirPath() + "/CBA03Link.exe",
               {QString::number(node), QString::number(nominal), QString::number(data), mode});
    if (!link.waitForFinished(-1) || link.exitStatus() != QProcess::NormalExit) {
        std::fprintf(stderr, "Studio Link: %s\n", qPrintable(link.errorString()));
        return 1;
    }
    return link.exitCode();
}

int automation(const QStringList &args) {
    if (auto code = nativeSession(args))
        return *code;
    if (args == QStringList{"schema"}) {
        QFile contract(QCoreApplication::applicationDirPath() + "/automation/schema.json");
        if (contract.open(QIODevice::ReadOnly)) {
            const auto bytes = contract.read(256 * 1024);
            const auto schema = QJsonDocument::fromJson(bytes).object();
            if (schema.value("studio_version") == STUDIO_VERSION && schema.value("api_version") == 1)
                return std::fwrite(bytes.constData(), 1, bytes.size(), stdout) == size_t(bytes.size()) ? 0 : 1;
        }
    }
    auto runtime = QCoreApplication::applicationDirPath() + "/runtime/";
    QLibrary python(runtime + "python312.dll");
    auto run = reinterpret_cast<int (*)(int, wchar_t **)>(python.resolve("Py_Main"));
    if (!run) {
        std::fprintf(stderr, "Studio CLI runtime unavailable: %s\n", qPrintable(python.errorString()));
        return 1;
    }
    QStringList command{runtime + "python.exe", "-B", "-s", "-X", "utf8", "-m", "cba03studio"};
    command.append(args);
    std::vector<std::wstring> wide;
    for (const auto &arg : command)
        wide.push_back(arg.toStdWString());
    std::vector<wchar_t *> argv;
    for (auto &arg : wide)
        argv.push_back(arg.data());
    argv.push_back(nullptr);
    return run(int(wide.size()), argv.data());
}
} // namespace

int main(int argc, char **argv) {
    if (argc > 1 && qstrcmp(argv[1], "--self-test") && qstrcmp(argv[1], "--update-failed") &&
        qstrcmp(argv[1], "-platform")) {
        QCoreApplication cli(argc, argv);
        CreateMutexW(nullptr, FALSE, L"CBA03Studio.Gui");
        return automation(cli.arguments().mid(1));
    }
    FreeConsole();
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
