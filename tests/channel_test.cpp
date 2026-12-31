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

void overflowTest() {
    TestChannel bus([] { return false; });
    int observed = 0;
    bus.observe = [&](const Frame &) { ++observed; };
    auto any = [](const Frame &) { return true; };
    for (bool poll : {false, true}) {
        for (int i = 0; i < 32769; ++i)
            bus.enqueue({1, {}});
        try {
            if (poll)
                bus.pump(true);
            else
                bus.wait(any, 100);
            throw std::logic_error("silent CAN queue overflow");
        } catch (const std::runtime_error &e) {
            require(QString::fromUtf8(e.what()).contains("溢出"), "wrong overrun reason");
        }
        require(observed == 0, "incomplete queue delivered after overflow");
        bus.enqueue({2, {}});
        require(bus.wait(any, 100).id == 2 && observed == 1, "queue did not recover after overrun");
        observed = 0;
    }
}

int main() {
    try {
        overflowTest();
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
        bus.enqueue({2, {}});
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
        cancelled = false;
        bus.enqueue({2, {}});
        try {
            bus.wait(match, 100);
            return 7;
        } catch (const std::runtime_error &e) {
            require(QString::fromUtf8(e.what()).contains("中断"), "accepted a reply after cancellation");
        }
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
