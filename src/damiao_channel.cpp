#include "adapter_channel.h"
#include "can_rates.h"
#include "damiao_frames.h"
#include <algorithm>

namespace {
// The single-channel adapter retains unread CAN and command replies across Windows USB handles.
// SDK 1.1.0 can interpret an old acknowledgement as its discovery reply and crash inside open_device().
void drainPreviousUsbSession() {
    struct UsbContext;
    struct UsbDevice;
    QLibrary lib(QCoreApplication::applicationDirPath() + "/libusb-1.0.dll");
    auto init = reinterpret_cast<int (*)(UsbContext **)>(lib.resolve("libusb_init"));
    auto exit = reinterpret_cast<void (*)(UsbContext *)>(lib.resolve("libusb_exit"));
    auto open = reinterpret_cast<UsbDevice *(*)(UsbContext *, quint16, quint16)>(
        lib.resolve("libusb_open_device_with_vid_pid"));
    auto close = reinterpret_cast<void (*)(UsbDevice *)>(lib.resolve("libusb_close"));
    auto claim = reinterpret_cast<int (*)(UsbDevice *, int)>(lib.resolve("libusb_claim_interface"));
    auto release = reinterpret_cast<int (*)(UsbDevice *, int)>(lib.resolve("libusb_release_interface"));
    auto read = reinterpret_cast<int (*)(UsbDevice *, quint8, unsigned char *, int, int *, unsigned int)>(
        lib.resolve("libusb_bulk_transfer"));
    require(init && exit && open && close && claim && release && read, "无法加载达妙 SDK 随附的 libusb");
    UsbContext *ctx = nullptr;
    require(init(&ctx) == 0, "初始化 USB 失败");
    auto cleanup = qScopeGuard([&] { exit(ctx); });
    auto dev = open(ctx, 0x34b7, 0x6877);
    require(dev, "无法打开达妙 USB 接口");
    auto closeDevice = qScopeGuard([&] { close(dev); });
    unsigned char buffer[32768];
    for (int iface : {0, 1}) {
        require(claim(dev, iface) == 0, "达妙 USB 接口被占用，请关闭 DMTool 的设备连接");
        auto releaseInterface = qScopeGuard([&] { release(dev, iface); });
        for (int batch = 0; batch < 16; ++batch) {
            int bytes = 0;
            int rc = read(dev, quint8(0x81 + iface), buffer, sizeof(buffer), &bytes, 40);
            if (rc == -7)
                break; // LIBUSB_ERROR_TIMEOUT means the input pipe is empty.
            require(rc == 0, "清理上次 USB 会话的接收数据失败");
        }
    }
}
class Damiao final : public AdapterChannel {
    dmcan_context *context = nullptr;
    dmcan_device_handle *device = nullptr;
    bool enabled = false;
    static inline Damiao *instance = nullptr;
    static void rx(dmcan_device_handle *, usb_rx_frame_t *raw) {
        if (auto frame = damiaoRx(*raw))
            instance->enqueue(std::move(*frame));
    }
    static void err(dmcan_device_handle *, usb_rx_frame_t *raw) {
        if (raw->head.channel != 0)
            return;
        // The single-channel adapter also reports counter updates alongside successful replies.
        if (raw->head.can_id == 0x01ffffff && raw->head.dlc == 8 &&
            std::all_of(raw->payload, raw->payload + 6, [](quint8 byte) { return byte == 0; })) {
            instance->reportCounterStatus();
            return;
        }
        instance->reportError();
    }

  public:
    using AdapterChannel::AdapterChannel;
    dmcan_channel_can_info_t original{}, currentConfig{};
    dmcan_ch_can_config_t originalTiming{};
    bool restoreRawTiming = false;
    bool changed = false;
    int open(int nominal, int data, bool detectApp, int savedRate) override {
        instance = this;
        dmcan_context_create(&context);
        require(context && dmcan_find_devices_with_type(context, USB2CANFD) == 1,
                "需要一块单通道达妙 USB2CANFD，请检查 USB 或关闭占用设备的 DMTool");
        drainPreviousUsbSession();
        require(dmcan_device_get(context, &device, 0) && dmcan_device_open(device),
                "无法打开达妙模块，请在 DMTool 中点击“关闭设备”");
        dmcan_device_hook_recv_callback(device, rx);
        dmcan_device_hook_sent_callback(device, [](dmcan_device_handle *, usb_rx_frame_t *) {});
        dmcan_device_hook_err_callback(device, err);
        require(dmcan_device_get_channel_baudrate(device, 0, &original), "无法读取达妙模块速率");
        if (original.can_baudrate == 0)
            restoreRawTiming = dmcan_device_get_channel_baudrate_details(device, 0, &originalTiming);
        if (detectApp) {
            const int adapterRate = original.canfd ? int(original.canfd_baudrate) : int(original.can_baudrate);
            const int rate = appListenRate(data ? data : nominal, savedRate, adapterRate);
            data = rate > 1000000 ? rate : 0;
            nominal = data ? 1000000 : rate;
        }
        configure(original, nominal, data);
        require(dmcan_device_enable_channel(device, 0), "开启 CAN 通道失败");
        enabled = true;
        return data ? data : nominal;
    }
    void configure(dmcan_channel_can_info_t info, int nominal, int data) {
        currentConfig = info;
        if (info.can_baudrate == quint32(nominal) && info.canfd == bool(data) &&
            (!data || (info.canfd_baudrate == quint32(data) && info.can_sp == .8f && info.canfd_sp == .75f)))
            return;
        auto previous = info.can_baudrate;
        info.channel = 0;
        info.canfd = data != 0;
        info.can_baudrate = nominal;
        info.canfd_baudrate = data ? data : 2000000;
        info.can_sp = data ? .8f : .75f;
        info.canfd_sp = .75f;
        require(dmcan_device_set_channel_baudrate(device, 0, info),
                QString("达妙模块拒绝 %1 bit/s，适配器报告原速率为 %2").arg(nominal).arg(previous));
        currentConfig = info;
        changed = true;
        clearError();
    }
    void speed(int nominal, int data) override {
        dmcan_channel_can_info_t info{};
        require(dmcan_device_get_channel_baudrate(device, 0, &info), "读取适配器当前速率失败");
        configure(info, nominal, data);
    }
    void retainSpeed() override {
        original = currentConfig;
        restoreRawTiming = changed = false;
    }
    void shutdown() override {
        if (enabled)
            dmcan_device_disable_channel(device, 0);
        if (changed) {
            if (restoreRawTiming)
                dmcan_device_set_channel_baudrate_details(device, 0, originalTiming);
            else
                dmcan_device_set_channel_baudrate(device, 0, original);
        }
        if (context)
            dmcan_context_destroy(context);
    }
    void send(Frame f) override {
        f.data = damiaoPayload(f);
        require(dmcan_device_send_can(device, 0, f.id, f.fd, f.ext, false, f.fd, f.data.size(),
                                      reinterpret_cast<quint8 *>(f.data.data())),
                "CAN 发送失败");
        if (observeTx)
            observeTx(f);
    }
};
} // namespace
std::unique_ptr<AdapterChannel> makeAdapter(std::function<bool()> cancel) {
    return std::make_unique<Damiao>(std::move(cancel));
}
