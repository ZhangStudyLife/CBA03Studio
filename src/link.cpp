#include "buffered_channel.h"
#include "can_rates.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#ifdef STUDIO_GS_USB
#include "gs_usb_channel.h"
#else
#include <dmcan.h>
#endif
#include <iostream>
#include <mutex>
#include <numbers>
#include <thread>
#include <windows.h>
#include <timeapi.h>
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
namespace {
std::mutex inputMutex;
std::condition_variable inputReady;
std::deque<QJsonObject> input;
std::atomic_bool ended = false, interruptWait = false;
void output(QString event, QJsonObject o = {}) {
    o["event"] = event;
    if (event == "sample")
        o["sampleMs"] = std::chrono::duration<double, std::milli>(Clock::now().time_since_epoch()).count();
    std::cout << "CBA " << QJsonDocument(o).toJson(QJsonDocument::Compact).constData() << std::endl;
}
void readCommands() {
    std::string line;
    while (std::getline(std::cin, line)) {
        auto cmd = QJsonDocument::fromJson(QByteArray::fromStdString(line)).object();
        bool urgent = cmd["op"] == "stop" || cmd["op"] == "estop" || cmd["op"] == "quit";
        std::lock_guard guard(inputMutex);
        if (cmd["op"] == "pulse") {
            cmd["receipt"] =
                double(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count());
            if (!input.empty() && input.back()["op"] == "pulse")
                input.pop_back();
        }
        if (urgent) {
            interruptWait = true;
            input.clear();
            input.push_front(cmd);
        } else
            input.push_back(cmd);
        inputReady.notify_one();
    }
    std::lock_guard guard(inputMutex);
    ended = true;
    inputReady.notify_one();
}
#ifndef STUDIO_GS_USB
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
class Damiao final : public BufferedChannel {
    dmcan_context *context = nullptr;
    dmcan_device_handle *device = nullptr;
    bool enabled = false;
    static inline Damiao *instance = nullptr;
    static void rx(dmcan_device_handle *, usb_rx_frame_t *raw) {
        if (raw->head.channel != 0 || raw->head.dir || raw->head.rtr)
            return;
        Frame f{raw->head.can_id,
                QByteArray(reinterpret_cast<char *>(raw->payload), dmcan_utils_get_len_from_dlc(raw->head.dlc)),
                bool(raw->head.ext), bool(raw->head.canfd)};
        instance->enqueue(std::move(f));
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
    using BufferedChannel::BufferedChannel;
    dmcan_channel_can_info_t original{}, currentConfig{};
    dmcan_ch_can_config_t originalTiming{};
    bool restoreRawTiming = false;
    bool changed = false;
    int open(int nominal, int data, bool detectApp = false, int savedRate = 0) {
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
    void retainSpeed() {
        original = currentConfig;
        restoreRawTiming = changed = false;
    }
    void shutdown() {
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
        int dlc = dmcan_utils_get_dlc_from_len(f.data.size());
        require(dlc >= 0 && dlc <= 15, "CAN 帧长度无效");
        f.data = f.data.leftJustified(dmcan_utils_get_len_from_dlc(dlc), 0);
        require(dmcan_device_send_can(device, 0, f.id, f.fd, f.ext, false, f.fd, f.data.size(),
                                      reinterpret_cast<quint8 *>(f.data.data())),
                "CAN 发送失败");
        if (observeTx)
            observeTx(f);
    }
};
using StudioChannel = Damiao;
#else
using StudioChannel = GsUsbChannel;
#endif
QString version(quint32 v) { return QString("%1.%2.%3").arg(v >> 16).arg((v >> 8) & 255).arg(v & 255); }
class Session {
  public:
    StudioChannel &bus;
    Protocol proto;
    QJsonObject latest;
    QMap<int, Clock::time_point> received;
    Clock::time_point linkStart = Clock::now();
    int queryIndex = 0;
    QMap<int, QString> watches;
    void setWatches(QJsonArray names) {
        for (const auto &key : watches)
            latest.remove(key);
        watches.clear();
        names.append("telemetry.torque");
        for (auto v : names) {
            QString name = v.toString();
            if (!name.startsWith("telemetry.") || !proto.endpoints.contains(name))
                continue;
            auto ep = proto.ep(name);
            auto type = ep["type"].toString();
            if (ep["access"].toString().contains('r') && type != "double" && !type.endsWith("64"))
                watches.insert(ep["id"].toInt(), name);
        }
    }
    void observeQuery(const Frame &f) {
        if (!f.ext || int((f.id >> 2) & 255) != proto.node || ((f.id >> 10) & 255) != 254)
            return;
        int type = (f.id >> 18) & 255;
        if (type == 0x20 && (f.id & 3) == 0 && f.data.size() >= 4) {
            int id = qFromBigEndian<quint16>(f.data.constData() + 1), size = quint8(f.data[3]);
            auto key = watches.value(id);
            if (!key.isEmpty() && size > 0 && size <= 4 && f.data.size() >= 4 + size) {
                QString t = proto.ep(key)["type"].toString();
                auto decoded = decodeValue(t, QByteArrayView(f.data).sliced(4, size));
                latest[key] = t == "bool" ? double(decoded == "true") : decoded.toDouble();
                if (key == "telemetry.torque")
                    latest["torque"] = latest[key];
            }
            return;
        }
        if (f.data.size() < 8)
            return;
        double a = real32(f.data), b = real32(QByteArrayView(f.data).sliced(4));
        switch (type) {
        case 0x41:
            if (proto.gear <= 0)
                return;
            latest["pos"] = a * 2 * std::numbers::pi / proto.gear;
            latest["vel"] = b * 2 * std::numbers::pi / proto.gear;
            break;
        case 0x42:
            latest["iq"] = a;
            latest["id"] = b;
            break;
        case 0x43:
            latest["motorTemp"] = a;
            latest["fetTemp"] = b;
            break;
        case 0x44:
            latest["vbus"] = a;
            latest["ibus"] = b;
            break;
        case 0x45:
            if (f.data[0] != 5)
                return;
            latest["fault"] = int(u32(QByteArrayView(f.data).sliced(4)));
            break;
        case 0x47:
            latest["power"] = a;
            latest["mechanical"] = b;
            break;
        default:
            return;
        }
        received[type] = Clock::now();
    }
    Clock::time_point publishedAt{};
    std::chrono::microseconds pollInterval(int bitrate) const {
        // Six standard telemetry queries and the selected endpoints share each round.
        // Budget about 30% of the nominal bus for request/reply pairs (~320 bits each).
        const qint64 reads = 6 + watches.size();
        const double budgetSeconds = reads * 320.0 / (0.30 * bitrate);
        const auto budget = std::chrono::ceil<std::chrono::microseconds>(std::chrono::duration<double>(budgetSeconds));
        return std::max(16667us, budget); // At most 60 complete samples per second.
    }
    void poll() {
        static constexpr int types[] = {0x41, 0x42, 0x43, 0x44, 0x45, 0x47};
        bus.pump(!driving && !ownsMotor);
        auto now = Clock::now();
        for (int type : types) {
            if (ended || interruptWait)
                return;
            QByteArray data(8, 0);
            if (type == 0x45)
                data[0] = 5;
            proto.send(5, type, data);
        }
        for (auto it = watches.cbegin(); it != watches.cend(); ++it) {
            if (ended || interruptWait)
                return;
            proto.send(4, 0x20, QByteArray(1, 0) + be16(it.key()) + char(4) + be32(0), 0);
        }
        if (now - linkStart > 2500ms) {
            for (int key : types)
                require(received.contains(key) && now - received[key] < 1800ms,
                        QString("查询 0x%1 无新回包，请检查电机与总线").arg(key, 2, 16));
        }
        if (std::all_of(std::begin(types), std::end(types),
                        [&](int key) { return received.value(key) > publishedAt; })) {
            publishedAt = now;
            latest["axis"] = (now - heartbeat < 600ms) ? axis : -1;
            latest["stream"] = driving;
            output("sample", latest);
        }
    }
    int axis = -1, faultSummary = -1;
    Clock::time_point heartbeat{}, lastDrive{};
    bool driving = false, ownsMotor = false, trace = false, boot = false, legacy = false, group = false;
    QByteArray legacyRequest(int op, QByteArray bytes, bool reply) {
        bus.send({quint32((op << 7) | proto.node), bytes, false, false});
        if (!reply)
            return {};
        return bus
            .wait(
                [&](const Frame &f) { return !f.ext && f.id == quint32((15 << 7) | proto.node) && f.data.size() == 8; },
                700)
            .data;
    }
    void legacyPoll() {
        static constexpr int ids[][2] = {{0, 1}, {2, 3}, {4, 5}, {13, 23}};
        static constexpr const char *names[][2] = {
            {"pos", "vel"}, {"iq", "id"}, {"torque", "vbus"}, {"fault", "legacyState"}};
        int i = queryIndex;
        auto response = legacyRequest(5, QByteArray(1, char(ids[i][0])) + char(ids[i][1]), true);
        for (int j = 0; j < 2; j++) {
            float value = std::bit_cast<float>(qFromLittleEndian<quint32>(response.constData() + 4 * j));
            latest[names[i][j]] = std::isfinite(value) ? QJsonValue(value) : QJsonValue();
        }
        queryIndex = (i + 1) % 4;
        if (!queryIndex) {
            int st = latest["legacyState"].toInt(-1);
            latest["axis"] = st == 0 ? 1 : st == 2 ? 8 : st == 1 ? 4 : -1;
            latest["stream"] = false;
            output("sample", latest);
        }
    }
    void legacyCommand(const QJsonObject &c) {
        int op = c["opcode"].toInt();
        auto a = c["a"].toDouble(), b = c["b"].toDouble();
        auto le = [](double n) {
            QByteArray bytes(4, 0);
            qToLittleEndian(std::bit_cast<quint32>(float(n)), bytes.data());
            return bytes;
        };
        if (op == 1 || op == 2 || op == 3) {
            legacyRequest(op, op == 3 ? le(a) : le(a) + le(b), true);
            return;
        }
        if (op == 4 || op == 5) {
            require(a == int(a) && a >= 0 && a <= 26 && b == int(b) && b >= 0 && b <= 26, "变量编号须为 0–26 的整数");
            auto reply = legacyRequest(op, QByteArray(1, char(a)) + char(b), true);
            QStringList values;
            for (int i : {0, 4})
                values << QString::number(std::bit_cast<float>(qFromLittleEndian<quint32>(reply.constData() + i)), 'g',
                                          8);
            output("progress", {{"text", QString("旧协议变量 %1 / %2 = %3").arg(a).arg(b).arg(values.join(" / "))}});
            return;
        }
        if (op == 6 || op == 7 || op == 8) {
            if (op == 6)
                ownsMotor = true;
            legacyRequest(6, QByteArray(1, char(op - 5)), false);
            if (op == 7)
                ownsMotor = false;
            return;
        }
        require(op == 0, "未知旧协议指令");
        auto hex = c["hex"].toString().simplified();
        hex.remove(' ');
        require(QRegularExpression("^[0-9a-fA-F]{16}$").match(hex).hasMatch(), "MIT 帧需要 8 个十六进制字节");
        auto bytes = QByteArray::fromHex(hex.toLatin1());
        if (bytes == QByteArray(7, char(0xff)) + char(0xfc))
            ownsMotor = true;
        legacyRequest(0, bytes, false);
    }
    void sendTarget() {
        if (!group) {
            proto.send(2, mode, target);
            return;
        }
        auto bytes = target;
        if (mode == 0 && proto.fd) {
            bytes = QByteArray(64, 0);
            std::copy(target.begin(), target.end(), bytes.begin() + 8 * proto.node);
        }
        proto.send(2, mode + 0x80, bytes, 0, 1 << proto.node);
    }
    QByteArray target;
    int mode = 0;
    Session(StudioChannel &b, int node, bool fd)
        : bus(b), proto{.bus = b, .node = node, .fd = fd, .endpoints = {}, .limits = {}} {
        bus.observeTx = [this](const Frame &f) {
            if (trace)
                output("frame",
                       {{"dir", "TX"}, {"id", QString::number(f.id, 16)}, {"data", QString(f.data.toHex(' '))}});
        };
        bus.observe = [this](const Frame &f) {
            if (trace)
                output("frame",
                       {{"dir", "RX"}, {"id", QString::number(f.id, 16)}, {"data", QString(f.data.toHex(' '))}});
            observeQuery(f);
            if (!f.ext || int((f.id >> 2) & 255) != proto.node || ((f.id >> 18) & 255) != 0x48 || f.data.size() < 8)
                return;
            heartbeat = Clock::now();
            axis = quint8(f.data[1]) >> 4;
            faultSummary = quint8(f.data[0]) & 31;
        };
    }
    void stop(bool emergency = false) {
        driving = false;
        ownsMotor = false;
        target.clear();
        if (legacy) {
            legacyRequest(6, QByteArray(1, 2), false);
            return;
        }
        if (!boot)
            proto.send(emergency ? 0 : 3, emergency ? 0xc0 : 0x63, QByteArray(8, 0), 0, emergency ? 255 : proto.node);
    }
    void connectMotor(QByteArray b = {}) {
        if (b.isEmpty()) {
            bus.flush();
            b = proto.query(0x46).data;
        }
        require(b.size() >= 8, "版本回包长度无效");
        proto.firmware = u32(QByteArrayView(b).sliced(4));
        output("version", {{"hw", version(u32(b))}, {"fw", version(u32(QByteArrayView(b).sliced(4)))}});
        proto.describe();
        proto.gear = proto.read("config.gr").toDouble();
        require(proto.gear > 0, "减速比无效");
        setWatches({});
        QJsonArray list;
        for (const auto &ep : proto.endpoints)
            list.append(ep);
        output("ready",
               {{"endpoints", list}, {"gear", proto.gear}, {"calibrated", proto.read("config.pre_calibrated")}});
    }
    void sample() {
        auto pair = [&](int type, QString a, QString b, double scale = 1.0) {
            auto data = proto.query(type).data;
            require(data.size() >= 8, "采样帧太短");
            latest[a] = real32(data) * scale;
            latest[b] = real32(QByteArrayView(data).sliced(4)) * scale;
        };
        pair(0x41, "pos", "vel", 2 * std::numbers::pi / proto.gear);
        pair(0x42, "iq", "id");
        pair(0x43, "motorTemp", "fetTemp");
        pair(0x44, "vbus", "ibus");
        pair(0x47, "power", "mechanical");
        auto e = proto.query(0x45, QByteArray(1, 5)).data;
        require(e.size() >= 8, "故障回包无效");
        latest["fault"] = int(u32(QByteArrayView(e).sliced(4)));
        latest["axis"] = axis;
        latest["stream"] = driving;
        output("sample", latest);
    }
    void start(int selected, const QJsonObject &values) {
        require(!driving, "请先停止当前指令");
        proto.loadLimits();
        require(proto.read("config.pre_calibrated") == "true", "设备尚未校准");
        require(proto.limits["can_timeout"] >= 30, "连续控制需要已启用的设备超时保护（至少 30 ms）");
        sample();
        require(axis == 1 && latest["fault"].toInt() == 0, "请确认关节空闲且无故障");
        group = values["group"].toBool();
        require(!group || (proto.node < 8 && selected < 4), "掩码广播支持节点 1–7 及 MIT、位置、速度、力矩模式");
        mode = selected;
        target = proto.control(mode, values);
        ownsMotor = true;
        proto.send(3, 0x62, QByteArray(8, 0));
        // Keep the firmware command watchdog fed with zero current until a new closed-loop heartbeat arrives.
        const auto deadline = Clock::now() + 1s;
        while (true) {
            require(!ended && !interruptWait && Clock::now() < deadline, "设备未进入闭环或操作已取消");
            proto.send(2, 0x04, floating(0));
            try {
                bus.wait(
                    [&](const Frame &f) {
                        return f.ext && int((f.id >> 2) & 255) == proto.node && ((f.id >> 18) & 255) == 0x48 &&
                               axis == 8 && faultSummary == 0;
                    },
                    10);
                break;
            } catch (const CanTimeout &) {
            }
        }
        require(!ended && !interruptWait, "使能已取消");
        driving = true;
        lastDrive = Clock::now();
        sendTarget();
    }
    void runCommand(QJsonObject c) {
        QString op = c["op"].toString(), name = c["name"].toString(), value = c["value"].toString();
        if (op == "pulse") {
            if (driving)
                lastDrive = Clock::time_point(std::chrono::milliseconds(qint64(c["receipt"].toDouble())));
            return;
        }
        if (op == "stop" || op == "estop") {
            stop(op == "estop");
            return;
        }
        if (op == "watch") {
            setWatches(c["names"].toArray());
            return;
        }
        if (op == "trace") {
            trace = c["enabled"].toBool();
            return;
        }
        if (legacy) {
            require(op == "legacy", "当前为旧协议连接");
            legacyCommand(c);
            return;
        }
        if (op == "start") {
            start(c["mode"].toInt(), c["values"].toObject());
            return;
        }
        if (op == "update") {
            require(driving && c["mode"].toInt() == mode, "连续控制未运行或模式已改变");
            target = proto.control(mode, c["values"].toObject());
            return;
        }
        require(!driving, "请先停止连续控制");
        require(!boot || op == "upgrade", "当前处于 Bootloader 模式");
        if (op == "read" || op == "write") {
            QString result = op == "read" ? proto.read(name) : proto.write(name, value);
            output("value", {{"name", name}, {"value", result}});
            if (op == "write" && name == "config.can_id")
                output("node", {{"value", proto.node}});
            if (op == "write" && name == "config.gr")
                proto.gear = result.toDouble();
        } else if (op == "action") {
            if (name == "action.motor_mode")
                ownsMotor = true;
            proto.action(name);
            if (name == "action.save") {
                std::this_thread::sleep_for(150ms);
                require(proto.read("system.save_status") == "1", "设备未确认保存成功");
            }
            if (name == "action.idle_mode")
                ownsMotor = false;
            if (name.contains("bootloader") || name.contains("reboot") || name.contains("dfu"))
                ended = true;
        } else if (op == "backup" || op == "restore") {
            QJsonObject values = c["values"].toObject(), backup;
            if (op == "restore") {
                require(!values.isEmpty(), "备份没有可恢复的参数");
                for (const auto &key : values.keys()) {
                    auto ep = proto.ep(key);
                    require(key.startsWith("config.") && ep["access"] == "rw" && values[key].isString(),
                            "备份含不适用端点 " + key);
                    encodeValue(ep["type"].toString(), values[key].toString());
                }
            }
            for (auto i = proto.endpoints.begin(); i != proto.endpoints.end(); ++i) {
                const auto &key = i.key();
                if (!key.startsWith("config.") || i.value()["access"] != "rw")
                    continue;
                if (op == "backup") {
                    backup[key] = proto.read(key);
                    if (backup.size() % 16 == 0)
                        output("progress", {{"text", QString("已读取 %1 个配置项").arg(backup.size())}});
                } else if (key != "config.can_id" && values.contains(key)) {
                    proto.write(key, values[key].toString());
                    output("progress", {{"text", "已读回 " + key}});
                }
            }
            if (op == "backup")
                output("backup", {{"values", backup}});
            else {
                if (values.contains("config.can_id")) {
                    proto.write("config.can_id", values["config.can_id"].toString());
                    output("node", {{"value", proto.node}});
                }
                proto.gear = proto.read("config.gr").toDouble();
            }
        } else if (op == "upgrade") {
            auto image = firmwareImage(c["path"].toString());
            if (!boot) {
                sample();
                require(axis == 1 && latest["fault"].toInt() == 0, "升级前请停止电机");
                proto.action("action.enter_bootloader_mode");
                std::this_thread::sleep_for(800ms);
            }
            boot = true;
            output("bootentered");
            bus.speed(500000, 0);
            upgrade(bus, image, [](QString s) { output("progress", {{"text", s}}); });
            output("flashed");
            ended = true;
        } else
            throw std::runtime_error("未知操作");
    }
};
} // namespace
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    auto args = app.arguments();
    if (args.size() < 5)
        return 2;
    const bool autoLegacy = args[4] == "auto-legacy";
    const bool automatic = autoLegacy || args[4] == "auto-app";
    if (args.size() != 5 && !(automatic && args.size() == 6))
        return 2;
    int node = args[1].toInt(), arb = args[2].toInt(), data = args[3].toInt();
    const auto rates = connectionRates(data ? data : arb, args.value(5).toInt(), autoLegacy);
    if (automatic) {
        data = rates.first() > 1000000 ? rates.first() : 0;
        arb = data ? 1000000 : rates.first();
    }
    bool recovery = args[4] == "boot";
    auto bus = new StudioChannel([] { return ended || interruptWait; });
    auto session = new Session(*bus, node, data > 0);
    int rc = 0;
    std::thread(readCommands).detach();
    try {
        int activeRate = bus->open(arb, data, args[4] == "auto-app", args.value(5).toInt());
        if (automatic) {
            auto found = detectRate(session->proto, rates, activeRate, autoLegacy, [&](int rate, bool listen) {
                require(!ended && !interruptWait, "操作已中断");
                output("rateAttempt", {{"rate", rate}, {"listen", listen}});
            });
            data = found.rate > 1000000 ? found.rate : 0;
            arb = data ? 1000000 : found.rate;
            output("rateDetected", {{"rate", found.rate}});
            if (autoLegacy) {
                session->legacy = true;
                session->legacyPoll();
                output("legacyready");
            } else {
                session->connectMotor(found.reply);
            }
#ifndef STUDIO_GS_USB
            bus->retainSpeed();
#endif
        } else if (args[4] == "scan") {
            QSet<int> nodes;
            bus->observe = [&](const Frame &f) {
                auto id = int((f.id >> 2) & 255);
                if (f.ext && ((f.id >> 18) & 255) == 0x48 && f.data.size() >= 8 && id > 0 && id < 128)
                    nodes.insert(id);
            };
            auto until = Clock::now() + 1500ms;
            while (Clock::now() < until && !ended && !interruptWait) {
                bus->pump(true);
                std::this_thread::sleep_for(10ms);
            }
            auto sorted = nodes.values();
            std::sort(sorted.begin(), sorted.end());
            QJsonArray ids;
            for (int id : sorted)
                ids.append(id);
            output("nodes", {{"ids", ids}});
            ended = true;
        } else if (recovery) {
            session->boot = true;
            output("bootready");
        } else if (args[4] == "legacy") {
            require(data == 0, "旧协议需要 Classic CAN");
            session->legacy = true;
            session->legacyPoll();
            output("legacyready");
        } else
            session->connectMotor();
        // Windows can round short timed waits to ~16 ms at the default clock resolution.
        const bool fineTimer = !session->boot && timeBeginPeriod(1) == TIMERR_NOERROR;
        auto restoreTimer = qScopeGuard([&] {
            if (fineTimer)
                timeEndPeriod(1);
        });
        auto sampleAt = Clock::now(), driveAt = Clock::now();
        int failures = 0;
        while (!ended) {
            QJsonObject c;
            {
                std::unique_lock g(inputMutex);
                if (input.empty() && !ended) {
                    auto wake = session->boot ? Clock::time_point::max() : sampleAt;
                    if (session->driving)
                        wake = std::min(wake, driveAt);
                    auto hasCommand = [] { return ended || !input.empty(); };
                    if (wake == Clock::time_point::max())
                        inputReady.wait(g, hasCommand);
                    else
                        inputReady.wait_until(g, wake, hasCommand);
                }
                if (!input.empty()) {
                    c = input.front();
                    input.pop_front();
                    interruptWait = false;
                }
            }
            if (!c.isEmpty()) {
                if (c["op"] == "quit")
                    break;
                try {
                    session->runCommand(c);
                    if (c["op"] != "pulse") {
                        session->linkStart = Clock::now();
                        output("done", {{"op", c["op"]}});
                    }
                } catch (const std::exception &e) {
                    if (session->ownsMotor)
                        session->stop();
                    output("error", {{"text", QString::fromUtf8(e.what())}});
                }
            }
            auto now = Clock::now();
            if (!interruptWait && !ended && session->driving && now >= driveAt) {
                if (now - session->lastDrive > 300ms || now - session->heartbeat > 500ms || session->axis != 8 ||
                    session->faultSummary != 0) {
                    session->stop();
                    output("error", {{"text", "控制已停：界面、心跳或驱动状态异常"}});
                } else
                    session->sendTarget();
                driveAt = now + 10ms;
            }
            if (!session->boot && now >= sampleAt && !interruptWait && !ended) {
                try {
                    if (session->legacy)
                        session->legacyPoll();
                    else
                        session->poll();
                    failures = 0;
                } catch (const std::exception &e) {
                    if (session->ownsMotor)
                        session->stop();
                    if (!interruptWait && ++failures >= 3)
                        throw;
                    if (!interruptWait)
                        output("warning", {{"text", QString::fromUtf8(e.what())}});
                }
                if (session->legacy) {
                    sampleAt = Clock::now() + 30ms;
                } else {
                    const auto interval = session->pollInterval(arb);
                    sampleAt += interval;
                    if (sampleAt <= now)
                        sampleAt = now + interval;
                }
            }
        }
    } catch (const std::exception &e) {
        output("fatal", {{"text", QString::fromUtf8(e.what())}});
        rc = 1;
    }
    if (session->ownsMotor) {
        try {
            session->stop();
        } catch (...) {
        }
    }
    // Bound the vendor SDK teardown, which can block after unplugging the USB device.
    std::thread([rc] {
        std::this_thread::sleep_for(1800ms);
        std::_Exit(rc);
    }).detach();
    bus->shutdown();
    std::_Exit(rc);
}
