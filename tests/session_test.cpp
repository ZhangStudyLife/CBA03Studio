#include "session.h"
#include <iostream>

class RecordingBus final : public BufferedChannel {
  public:
    using BufferedChannel::BufferedChannel;
    QList<Frame> sent;
    void send(Frame f) override {
        sent.append(f);
        if (observeTx)
            observeTx(f);
    }
    void speed(int, int) override {}
};

int main() {
    try {
        std::atomic_bool ended = false, interrupted = false;
        RecordingBus bus([] { return false; });
        QList<QString> events;
        Session s(bus, 3, true, ended, interrupted, [&](QString event, QJsonObject) { events.append(event); });
        s.proto.endpoints["telemetry.test"] = {{"id", 11}, {"type", "float"}, {"access", "r"}};
        auto idleBudget = s.pollInterval(50000);
        s.runCommand({{"op", "watch"}, {"names", QJsonArray{"telemetry.test", "telemetry.test", "config.gr"}}});
        require(s.pollInterval(50000) > idleBudget, "watch not included in bus load budget");
        s.runCommand({{"op", "trace"}, {"enabled", true}});
        interrupted = true;
        s.poll();
        require(bus.sent.isEmpty(), "cancelled poll sent a frame");
        interrupted = false;
        RecordingBus silentBus([] { return false; });
        Session silent(silentBus, 3, true, ended, interrupted, [](QString, QJsonObject) {});
        silent.poll();
        // One session is still handshaking while the other is already waiting for replies.
        QThread::msleep(2600);
        s.poll();
        require(bus.sent.size() == 7 && events.count("frame") == 7, "watch duplicated or query not traced");
        try {
            silent.poll();
            return 3;
        } catch (const std::runtime_error &e) {
            require(QString::fromUtf8(e.what()).contains("0x41"), "missing telemetry should time out");
        }
        auto last = bus.sent.last();
        require(last.data.toHex() == "00000b0400000000", "wrong endpoint on wire");
        s.boot = true;
        bus.sent.clear();
        for (auto op : {"read", "start", "update"}) {
            try {
                s.runCommand({{"op", op}});
                return 2;
            } catch (const std::runtime_error &e) {
                require(QString::fromUtf8(e.what()).contains("Bootloader"), "incorrect boot mode guard");
            }
        }
        require(bus.sent.isEmpty(), "application command on boot channel");
        s.boot = false;
        s.runCommand({{"op", "estop"}});
        require(((bus.sent.last().id >> 10) & 255) == 255 && ((bus.sent.last().id >> 18) & 255) == 0xc0,
                "broadcast stop address");
        s.driving = s.ownsMotor = true;
        bus.observeTx = [](const Frame &) { throw std::runtime_error("send failed"); };
        try {
            s.stop();
            return 4;
        } catch (const std::runtime_error &) {
            require(!s.driving && s.ownsMotor, "failed stop should suppress targets but allow shutdown to retry");
        }
        bus.observeTx = {};
        s.legacy = true;
        s.runCommand({{"op", "stop"}});
        require(!s.ownsMotor && !bus.sent.last().ext && bus.sent.last().data.toHex() == "02", "legacy stop encoding");
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
