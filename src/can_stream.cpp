#include "can_stream.h"
#include "adapter_channel.h"
#include <iostream>
#include <thread>

// One stdout writer at a time. TX acknowledgements and asynchronous RX share a JSONL pipe.
int runCanStream(int nominal, int data) {
    std::mutex writer;
    auto emitLine = [&](QJsonObject obj) {
        std::lock_guard lock(writer);
        std::cout << QJsonDocument(obj).toJson(QJsonDocument::Compact).constData() << '\n' << std::flush;
    };
    auto bus = makeAdapter([] { return false; });
    auto close = qScopeGuard([&] { bus->shutdown(); });
    try {
        require(nominal > 0 && data >= 0, "Invalid CAN bitrate");
        bus->open(nominal, data, false, 0);
        emitLine({{"event", "ready"}});
        std::jthread reader([&](std::stop_token stop) {
            try {
                while (!stop.stop_requested()) {
                    try {
                        auto f = bus->wait([](const Frame &) { return true; }, 20);
                        emitLine({{"event", "rx"},
                                  {"id", qint64(f.id)},
                                  {"ext", f.ext},
                                  {"fd", f.fd},
                                  {"hex", QString::fromLatin1(f.data.toHex())}});
                    } catch (const CanTimeout &) {
                        continue;
                    }
                }
            } catch (const std::exception &e) {
                emitLine({{"event", "error"}, {"text", QString::fromUtf8(e.what())}});
            }
        });
        std::string line;
        while (std::getline(std::cin, line)) {
            auto obj = QJsonDocument::fromJson(QByteArray::fromStdString(line)).object();
            auto hex = obj["hex"].toString().toLatin1();
            auto bytes = QByteArray::fromHex(hex);
            auto id = obj["id"].toInteger(-1);
            bool ext = obj["ext"].toBool(), fd = obj["fd"].toBool();
            require(obj["hex"].isString() && bytes.toHex() == hex.toLower() && bytes.size() <= (fd ? 64 : 8) &&
                        (!fd || data > 0) && id >= 0 && id <= (ext ? 0x1fffffff : 0x7ff),
                    "Invalid CAN frame");
            bus->send({quint32(id), bytes, ext, fd});
            emitLine({{"event", "sent"}});
        }
        return 0;
    } catch (const std::exception &e) {
        emitLine({{"event", "error"}, {"text", QString::fromUtf8(e.what())}});
        return 2;
    }
}
