#include "adapter_channel.h"
#include <canfd/device.hpp>
#include <iostream>
#include <thread>

// Use the real SDK types and substitute only the USB-facing calls.
namespace {
int deviceCount = 0;
canfd::BusConfig active;
canfd::CanFrame sent;
bool tagged = false, closed = false;
std::atomic<int> received = 0;
} // namespace
namespace canfd {
struct CanFdBus::Impl {};
CanFdBus::CanFdBus(const DeviceSelector &) {}
CanFdBus::~CanFdBus() = default;
std::vector<AdapterInfo> scanAdapters(uint16_t vid, uint16_t pid) {
    require(vid == 0x1d50 && pid == 0x606f, "adapter VID/PID");
    return std::vector<AdapterInfo>(deviceCount);
}
void CanFdBus::open(const AdapterInfo &) { closed = false; }
void CanFdBus::close() { closed = true; }
void CanFdBus::configure(const BusConfig &config) { active = config; }
void CanFdBus::send(const CanFrame &frame, bool echo) {
    sent = frame;
    tagged = echo;
}
bool CanFdBus::receive(CanFrame &frame, std::chrono::milliseconds) {
    auto n = received.fetch_add(1);
    if (n > 3) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return false;
    }
    frame.id = 100 + n;
    frame.remote = n == 0;
    frame.echo = n == 1;
    frame.channel = n == 2;
    frame.error = n == 2;
    frame.fd = true;
    frame.size = 1;
    frame.data[0] = 0xab;
    return true;
}
} // namespace canfd
int main() {
    try {
        auto adapter = makeAdapter([] { return false; });
        try {
            adapter->open(1000000, 0, true, 0);
            return 2;
        } catch (const std::runtime_error &) {
        }
        deviceCount = 1;
        require(adapter->open(1000000, 0, true, 2000000) == 2000000 && active.fd && active.hw_timestamp &&
                    active.drop_echo && active.data_bitrate == 2000000,
                "FD setup");
        auto frame = adapter->wait([](const Frame &) { return true; }, 1000);
        require(frame.id == 103 && frame.fd && frame.data.toHex() == "ab", "RX filtering");
        adapter->send({0x123, QByteArray::fromHex("afff"), true, true});
        require(tagged && sent.id == 0x123 && sent.fd && sent.brs && sent.extended && sent.size == 2 &&
                    sent.data[0] == 0xaf,
                "FD TX");
        adapter->speed(500000, 0);
        require(!active.fd && active.bitrate == 500000, "Classic reconfiguration");
        adapter->shutdown();
        require(closed, "bus still open");
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
