#include "link_ipc.h"

QByteArray eventLine(const QString &event, QJsonObject payload) {
    payload["event"] = event;
    return "CBA " + QJsonDocument(payload).toJson(QJsonDocument::Compact) + '\n';
}

LinkProcess::LinkProcess() {
    connect(this, &QProcess::started, this, [this] { pending.clear(); });
    connect(this, &QProcess::readyReadStandardOutput, this, &LinkProcess::readEvents);
    connect(this, &QProcess::finished, this, [this] { readEvents(); });
}

void LinkProcess::readEvents() {
    pending += readAllStandardOutput();
    qsizetype offset = 0;
    for (;;) {
        auto end = pending.indexOf('\n', offset);
        if (end < 0)
            break;
        auto line = QByteArrayView(pending).sliced(offset, end - offset);
        offset = end + 1;
        if (!line.startsWith("CBA "))
            continue;
        auto event = QJsonDocument::fromJson(line.sliced(4).toByteArray()).object();
        if (onEvent && event.value("event").isString())
            onEvent(event);
    }
    pending.remove(0, offset);
}

void LinkProcess::sendCommand(const QJsonObject &command) {
    write(QJsonDocument(command).toJson(QJsonDocument::Compact) + '\n');
}
