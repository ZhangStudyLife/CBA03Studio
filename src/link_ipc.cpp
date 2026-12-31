#include "link_ipc.h"
#include <istream>
#include <stdexcept>

// A complete firmware descriptor is at most 64 KiB. Allow extra space for JSON and configuration backups.
static constexpr qsizetype maxLineBytes = 256 * 1024;

QJsonObject readLinkMessage(std::istream &input) {
    QByteArray line;
    char chunk[4096];
    for (;;) {
        input.getline(chunk, sizeof(chunk));
        const auto count = input.gcount() - (input.good() ? 1 : 0); // getline counts the delimiter but omits it.
        if (input.bad() || (!count && input.fail() && !input.eof()) || count > maxLineBytes - line.size())
            throw std::runtime_error("通信指令读取失败或长度超限");
        if (input.fail() && !input.eof()) {
            line.append(chunk, count);
            input.clear();
            continue;
        }
        if (!count && input.eof() && line.isEmpty())
            return {};
        if (line.isEmpty())
            line = QByteArray::fromRawData(chunk, count);
        else
            line.append(chunk, count);
        auto object = QJsonDocument::fromJson(line).object();
        if (object.isEmpty())
            throw std::runtime_error("通信指令格式无效");
        return object;
    }
}

QByteArray eventLine(const QString &event, QJsonObject payload) {
    payload["event"] = event;
    return "CBA " + QJsonDocument(payload).toJson(QJsonDocument::Compact) + '\n';
}

LinkProcess::LinkProcess() {
    // The SDK can write diagnostics to stderr. Studio receives its own errors as structured events.
    setStandardErrorFile(QProcess::nullDevice());
    connect(this, &QProcess::readyReadStandardOutput, this, &LinkProcess::readEvents);
    connect(this, &QProcess::finished, this, [this] {
        readEvents();
        pending.clear();
        discarding = false;
    });
}

void LinkProcess::readEvents() {
    const auto bytes = readAllStandardOutput();
    qsizetype offset = 0;
    while (offset < bytes.size()) {
        const auto end = bytes.indexOf('\n', offset);
        auto line = QByteArrayView(bytes).sliced(offset, (end < 0 ? bytes.size() : end) - offset);
        offset = end < 0 ? bytes.size() : end + 1;
        if (discarding || line.size() > maxLineBytes - pending.size()) {
            pending.clear();
            discarding = end < 0;
            continue;
        }
        if (end < 0 || !pending.isEmpty()) {
            pending.append(line.data(), line.size());
            if (end < 0)
                return;
            line = pending;
        }
        QJsonObject event;
        if (line.startsWith("CBA "))
            event = QJsonDocument::fromJson(QByteArray::fromRawData(line.data() + 4, line.size() - 4)).object();
        pending.clear();
        if (onEvent && event.value("event").isString())
            onEvent(event);
    }
}

void LinkProcess::sendCommand(const QJsonObject &command) {
    write(QJsonDocument(command).toJson(QJsonDocument::Compact) + '\n');
}
