#include "link_output.h"
#include <iostream>
#include <sstream>

bool slowConsumer() {
    int failures = 0;
    auto fail = [&](QString) { ++failures; };
    LinkOutput output(fail);
    for (int i = 0; i < 5000; ++i)
        output("frame", {{"id", i}, {"dir", "RX"}});
    output("done", {{"op", "estop"}});
    output.close();
    std::ostringstream trace;
    output.writeTo(trace);
    const auto bytes = QByteArray::fromStdString(trace.str());
    if (failures || bytes.size() > 70 * 1024 || bytes.count("\"event\":\"warning\"") != 1 ||
        !bytes.endsWith(eventLine("done", {{"op", "estop"}})))
        return false;
    LinkOutput full(fail);
    const QString text(4096, 'x');
    for (int i = 0; i < 1000; ++i)
        full("sample", {{"data", text}});
    full.close();
    std::ostringstream samples;
    full.writeTo(samples);
    if (failures != 1 || samples.str().size() >= 260 * 1024 ||
        samples.str().find("\"event\":\"fatal\"") == std::string::npos)
        return false;
    LinkOutput broken(fail);
    broken("ready");
    broken.close();
    std::ostringstream pipe;
    pipe.setstate(std::ios::badbit);
    broken.writeTo(pipe);
    return failures == 2;
}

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
    if (!slowConsumer())
        return 10;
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
