#include "buffered_channel.h"
#include <iostream>

class TestChannel final : public BufferedChannel {
  public:
    using BufferedChannel::BufferedChannel;
    using BufferedChannel::enqueue;
    using BufferedChannel::reportCounterStatus;
    using BufferedChannel::reportError;
    void send(Frame) override {}
    void speed(int, int) override {}
};

int main() {
    try {
        bool cancelled = false;
        TestChannel bus([&] { return cancelled; });
        QList<quint32> seen;
        bus.observe = [&](const Frame &f) { seen.append(f.id); };
        bus.enqueue({1, {}});
        bus.enqueue({2, {}});
        auto match = [](const Frame &f) { return f.id == 2; };
        require(bus.wait(match, 100).id == 2 && seen == QList<quint32>{1, 2}, "filter or observation order");
        bus.enqueue({3, {}});
        bus.flush();
        bus.pump();
        require(seen.size() == 2, "flushed frame was delivered");
        bus.reportCounterStatus();
        bus.pump(true);
        bus.reportError();
        try {
            bus.wait(match, 100);
            return 2;
        } catch (const CanNoReply &) {
        }
        try {
            bus.wait(match, 5);
            return 3;
        } catch (const CanTimeout &) {
        }
        bus.reportCounterStatus();
        try {
            bus.wait(match, 5);
            return 4;
        } catch (const CanTimeout &) {
            return 5;
        } catch (const CanNoReply &) {
        }
        bus.observe = [&](const Frame &f) {
            seen.append(f.id);
            cancelled = true;
        };
        bus.enqueue({4, {}});
        bus.enqueue({5, {}});
        bus.pump();
        require(seen == QList<quint32>{1, 2, 4}, "cancelled pump processed the entire backlog");
        try {
            bus.wait(match, 100);
            return 6;
        } catch (const std::runtime_error &e) {
            require(QString::fromUtf8(e.what()).contains("中断"), "wrong cancellation reason");
        }
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
