#include "link_ipc.h"
#include <iostream>
#include <sstream>

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    if (app.arguments().contains("--peer")) {
        std::cout << "SDK output\nCBA not-json\nCBA []\nCBA {\"event\":\"pro" << std::flush;
        std::string command;
        if (!std::getline(std::cin, command))
            return 2;
        auto received = QJsonDocument::fromJson(QByteArray::fromStdString(command)).object();
        if (received["op"] != "read")
            return 3;
        std::cerr << std::string(512 * 1024, 'x') << std::flush;
        std::cout << "gress\",\"text\":\"ok\"}\r\n"
                  << "CBA {\"event\":\"oversized\",\"text\":\"" << std::string(1024 * 1024, 'z') << "\"}\n"
                  << eventLine("done", received).constData() << "CBA {" << std::flush;
        return 0;
    }
    std::istringstream commands("{\"op\":\"restore\",\"data\":\"" + std::string(65536, 'a') +
                                "\"}\r\n{\"op\":\"quit\"}");
    if (readLinkMessage(commands).value("data").toString().size() != 65536 ||
        readLinkMessage(commands).value("op") != "quit" || !readLinkMessage(commands).isEmpty())
        return 8;
    for (const auto &bad : {std::string("invalid\n"), std::string(1024 * 1024, 'x')}) {
        std::istringstream input(bad);
        try {
            readLinkMessage(input);
            return 9;
        } catch (const std::runtime_error &) {
        }
    }
    LinkProcess peer;
    QList<QJsonObject> events;
    peer.onEvent = [&](QJsonObject payload) { events.append(payload); };
    for (int i = 0; i < 2; ++i) {
        peer.start(app.applicationFilePath(), {"--peer"});
        if (!peer.waitForStarted(3000) || !peer.waitForReadyRead(3000) || !events.isEmpty())
            return 4;
        peer.sendCommand({{"op", "read"}, {"name", "实测"}});
        if (!peer.waitForFinished(3000) || peer.exitCode() != 0)
            return 5;
        if (events.size() != 2 || events[0].value("event") != "progress" || events[1].value("name") != "实测" ||
            events[1].value("event") != "done")
            return 6;
        if (!peer.readAllStandardError().isEmpty())
            return 7;
        events.clear();
    }
}
