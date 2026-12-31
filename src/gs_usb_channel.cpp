#include "adapter_channel.h"
#include "can_rates.h"
#include <canfd/device.hpp>
#include <chrono>
#include <thread>

namespace {
class GsUsbChannel final : public AdapterChannel {
    canfd::CanFdBus bus;
    canfd::AdapterInfo adapter;
    std::jthread reader;

  public:
    using AdapterChannel::AdapterChannel;
    int open(int nominal, int data, bool detectApp, int savedRate) override {
        const auto devices = canfd::scanAdapters(0x1d50, 0x606f);
        require(devices.size() == 1, "请连接一块已切换 gs_usb 固件的单路 USB2CANFD");
        adapter = devices.front();
        if (detectApp && nominal == 1000000 && !data)
            data = appListenRate(nominal, savedRate, 0);
        speed(nominal, data);
        return data ? data : nominal;
    }
    void speed(int nominal, int data) override {
        shutdown();
        flush();
        clearError();
        bus.open(adapter);
        canfd::BusConfig config;
        config.bitrate = nominal;
        config.fd = data > 0;
        config.data_bitrate = data;
        config.sample_point = 0.875;
        // The DM gs_usb firmware appends a 32-bit hardware timestamp to RX frames.
        config.hw_timestamp = true;
        config.drop_echo = true;
        bus.configure(config);
        reader = std::jthread([this](std::stop_token stop) {
            try {
                while (!stop.stop_requested()) {
                    canfd::CanFrame rx;
                    if (!bus.receive(rx, std::chrono::milliseconds(30)))
                        continue;
                    if (rx.channel != 0)
                        continue;
                    if (rx.error || rx.overflow) {
                        reportError();
                        continue;
                    }
                    if (!rx.remote && !rx.echo)
                        enqueue({rx.id, QByteArray(reinterpret_cast<const char *>(rx.data.data()), rx.size),
                                 rx.extended, rx.fd});
                }
            } catch (const std::exception &) {
                reportError();
            }
        });
    }
    void send(Frame f) override {
        canfd::CanFrame tx;
        require(f.data.size() <= (f.fd ? 64 : 8), "CAN 数据长度无效");
        tx.id = f.id;
        tx.extended = f.ext;
        tx.fd = tx.brs = f.fd;
        tx.size = f.data.size();
        std::copy(f.data.cbegin(), f.data.cend(), tx.data.begin());
        bus.send(tx, true);
        if (observeTx)
            observeTx(f);
    }
    void shutdown() override {
        if (reader.joinable()) {
            reader.request_stop();
            reader.join();
        }
        bus.close();
    }
};
} // namespace
std::unique_ptr<AdapterChannel> makeAdapter(std::function<bool()> cancel) {
    return std::make_unique<GsUsbChannel>(std::move(cancel));
}
