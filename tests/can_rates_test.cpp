#include "can_rates.h"
#include <deque>
#include <iostream>

class TestBus final : public Channel {
  public:
    int active = 1000000, motorRate = 5000000, node = 1, probes = 0;
    bool heartbeat = true, legacy = false, usbFault = false;
    QList<int> switches;
    std::deque<Frame> replies;
    void flush() override { replies.clear(); }
    void speed(int arb, int data) override {
        require(!data || arb == 1000000, "invalid FD arbitration bitrate");
        if (usbFault)
            throw std::runtime_error("USB unavailable");
        active = data ? data : arb;
        switches.append(active);
    }
    void send(Frame f) override {
        ++probes;
        if (legacy) {
            require(!f.fd && !f.ext && f.id == ((5 << 7) | 1) && f.data.toHex() == "0001", "unexpected legacy write");
            if (active == motorRate)
                replies.push_back({quint32((15 << 7) | node), QByteArray(8, 0), false, false});
            return;
        }
        const auto seq = f.id & 3;
        require(f.ext && f.id == ((5u << 26) | (0x46u << 18) | (1u << 10) | (254u << 2) | seq) &&
                    f.data == QByteArray(8, 0),
                "expected only a read-only version request");
        if (f.fd != (motorRate > 1000000) || !canReceive())
            return;
        const quint32 id = (5u << 26) | (0x46u << 18) | (254u << 10) | (quint32(node) << 2) | seq;
        auto version = QByteArray::fromHex("0004025900010005");
        replies.push_back({id ^ 1u, version, true, f.fd});
        replies.push_back({id, version.left(3), true, f.fd});
        replies.push_back({id, version, true, !f.fd});
        replies.push_back({id, version, true, f.fd});
    }
    bool canReceive() const { return active == motorRate || (active > 1000000 && motorRate == 1000000); }
    Frame wait(const std::function<bool(const Frame &)> &match, int) override {
        while (!replies.empty()) {
            auto f = replies.front();
            replies.pop_front();
            if (match(f))
                return f;
        }
        Frame hb{(6u << 26) | (0x48u << 18) | (quint32(node) << 2), QByteArray(8, 0), true, motorRate > 1000000};
        if (heartbeat && canReceive() && match(hb))
            return hb;
        throw CanTimeout();
    }
};

int main() {
    try {
        int cases = 0;
        for (bool legacy : {false, true}) {
            const auto rates = connectionRates(legacy ? 5000000 : 250000, 500000, legacy);
            require(rates.size() == (legacy ? 8 : 11) && QSet<int>(rates.begin(), rates.end()).size() == rates.size(),
                    "duplicate or missing presets");
            for (int rate : rates) {
                for (bool heartbeat : {true, false}) {
                    TestBus bus;
                    bus.motorRate = rate;
                    bus.heartbeat = heartbeat && !legacy;
                    bus.legacy = legacy;
                    bus.active = rates.first();
                    Protocol proto{.bus = bus, .node = 1, .fd = false, .endpoints = {}, .limits = {}};
                    auto found = detectRate(proto, rates, bus.active, legacy, [](int, bool) {});
                    require(found.rate == rate && proto.fd == (rate > 1000000) && found.reply.size() == 8,
                            "wrong rate, frame format or incomplete confirmation");
                    if (rate == rates.first())
                        require(bus.switches.isEmpty(), "a working preferred rate should connect directly");
                    ++cases;
                }
            }
        }
        require(appListenRate(1000000, 0, 1000000) == 5000000 && appListenRate(500000, 0, 5000000) == 5000000 &&
                    appListenRate(2000000, 0, 1000000) == 2000000,
                "unsafe initial listen timing");
        TestBus bus;
        bus.active = bus.motorRate = 5000000;
        bus.node = 2;
        Protocol proto{.bus = bus, .node = 1, .fd = true, .endpoints = {}, .limits = {}};
        auto rates = connectionRates(1000000, 5000000, false);
        auto failure = [&](auto progress) -> QString {
            try {
                detectRate(proto, rates, bus.active, false, progress);
            } catch (const std::runtime_error &e) {
                return QString::fromUtf8(e.what());
            }
            return {};
        };
        auto quiet = [](int, bool) {};
        require(failure(quiet).contains("节点 2") && bus.switches.isEmpty(), "wrong node or disruption of a live bus");
        bus.heartbeat = false;
        require(failure(quiet).contains("11") && bus.probes > 1, "scan did not exhaust presets");
        bus.usbFault = true;
        require(failure(quiet) == "USB unavailable", "USB failure swallowed by scanning");
        int attempts = 0;
        require(failure([&](int, bool) {
                    if (++attempts == 2)
                        throw std::runtime_error("cancelled");
                }) == "cancelled",
                "cancelled search kept running");
        std::cout << cases
                  << " rate/heartbeat cases plus wrong node, exhaustion, USB failure and cancellation passed\n";
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
