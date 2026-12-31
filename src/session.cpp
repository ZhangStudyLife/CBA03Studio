#include "session.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <thread>
#include <utility>
using namespace std::chrono_literals;
namespace {
QString version(quint32 v) { return QString("%1.%2.%3").arg(v >> 16).arg((v >> 8) & 255).arg(v & 255); }
} // namespace

void Session::setWatches(QJsonArray names) {
    QMap<int, Watch> selected;
    names.append("telemetry.torque");
    for (auto v : names) {
        QString name = v.toString();
        const auto ep = proto.endpoints.constFind(name);
        if (!name.startsWith("telemetry.") || ep == proto.endpoints.cend() ||
            !ep->value("access").toString().contains('r'))
            continue;
        const auto type = ep->value("type").toString();
        const int width = endpointWidth(type);
        if (width == 0 || width > 4)
            continue;
        const auto id = ep->value("id").toInt();
        if (selected.contains(id))
            continue;
        const auto previous = watches.find(id);
        if (previous != watches.end() && previous->name == name && previous->type == type) {
            // Keep any reply already drained by the drive loop but not yet published to the CSV.
            selected.insert(id, previous.value());
            watches.erase(previous);
        } else
            selected.insert(id, {name, type, QByteArray(1, 0) + be16(id) + char(4) + be32(0)});
    }
    for (const auto &removed : std::as_const(watches)) {
        latest.remove(removed.name);
        if (removed.name == "telemetry.torque")
            latest.remove("torque");
    }
    watches = std::move(selected);
}

void Session::publishSample(Clock::time_point now) {
    for (auto &watch : watches) {
        if (!watch.fresh) {
            latest.remove(watch.name);
            if (watch.name == "telemetry.torque")
                latest.remove("torque");
        }
        watch.fresh = false;
    }
    latest["axis"] = heartbeatFresh(now) ? axis : -1;
    latest["stream"] = driving;
    output("sample", latest);
}

void Session::observeQuery(const Frame &f) {
    if (!f.ext || f.fd != proto.fd || (f.id & 3) != 0 || int((f.id >> 2) & 255) != proto.node ||
        ((f.id >> 10) & 255) != 254)
        return;
    int type = (f.id >> 18) & 255;
    if (type == 0x20 && f.data.size() >= 4) {
        int id = qFromBigEndian<quint16>(f.data.constData() + 1), size = quint8(f.data[3]);
        auto watch = watches.find(id);
        if (watch != watches.end() && size > 0 && size <= 4 && f.data.size() >= 4 + size) {
            double value;
            if (watch->type == "float" && size == 4)
                value = std::bit_cast<float>(qFromLittleEndian<quint32>(f.data.constData() + 4));
            else {
                const auto decoded = decodeValue(watch->type, QByteArrayView(f.data).sliced(4, size));
                value = watch->type == "bool" ? double(decoded == "true") : decoded.toDouble();
            }
            watch->fresh = true;
            latest[watch->name] = value;
            if (watch->name == "telemetry.torque")
                latest["torque"] = value;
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
    received[type - 0x41] = {f.receivedAt, true};
}

std::chrono::microseconds Session::pollInterval(int bitrate) const {
    // Six standard telemetry queries and the selected endpoints share each round.
    // Budget about 30% of the nominal bus for request/reply pairs (~320 bits each).
    const qint64 reads = 6 + watches.size();
    const double budgetSeconds = reads * 320.0 / (0.30 * bitrate);
    const auto budget = std::chrono::ceil<std::chrono::microseconds>(std::chrono::duration<double>(budgetSeconds));
    return std::max(16667us, budget); // At most 60 complete samples per second.
}

void Session::poll() {
    static constexpr int types[] = {0x41, 0x42, 0x43, 0x44, 0x45, 0x47};
    static const QByteArray zeros(8, 0), faultQuery = QByteArray::fromHex("0500000000000000");
    bus.pump(!driving && !ownsMotor);
    auto now = Clock::now();
    for (int type : types) {
        if (ended || interruptWait)
            return;
        proto.send(5, type, type == 0x45 ? faultQuery : zeros);
    }
    for (const auto &watch : std::as_const(watches)) {
        if (ended || interruptWait)
            return;
        proto.send(4, 0x20, watch.request);
    }
    // Discovery and descriptor reads can take longer than the first telemetry timeout.
    if (pollStart == Clock::time_point{})
        pollStart = now;
    bool complete = true;
    for (int type : types) {
        const auto &reply = received[type - 0x41];
        if (now - pollStart > 2500ms && (reply.receivedAt == Clock::time_point{} || now - reply.receivedAt >= 1800ms))
            throw std::runtime_error(QString("查询 0x%1 无新回包，请检查电机与总线").arg(type, 2, 16).toStdString());
        complete &= reply.fresh;
    }
    if (complete) {
        // Fast replies can share a clock tick with publication of the preceding sample.
        for (auto &reply : received)
            reply.fresh = false;
        publishSample(now);
    }
}

QByteArray Session::legacyRequest(int op, QByteArray bytes, bool reply) {
    bus.send({quint32((op << 7) | proto.node), bytes, false, false});
    if (!reply)
        return {};
    return bus
        .wait(
            [&](const Frame &f) {
                return !f.ext && !f.fd && f.id == quint32((15 << 7) | proto.node) && f.data.size() == 8;
            },
            700)
        .data;
}

void Session::legacyPoll() {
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

void Session::legacyCommand(const QJsonObject &c) {
    int op = c["opcode"].toInt(-1);
    auto a = c["a"].toDouble(qQNaN()), b = c["b"].toDouble(qQNaN());
    auto le = [](double n) {
        QByteArray bytes(4, 0);
        qToLittleEndian(floatBits(n), bytes.data());
        return bytes;
    };
    if (op == 1 || op == 2 || op == 3) {
        legacyRequest(op, op == 3 ? le(a) : le(a) + le(b), true);
        return;
    }
    if (op == 4 || op == 5) {
        require(a >= 0 && a <= 26 && a == int(a) && b >= 0 && b <= 26 && b == int(b), "变量编号须为 0–26 的整数");
        auto reply = legacyRequest(op, QByteArray(1, char(a)) + char(b), true);
        QStringList values;
        for (int i : {0, 4})
            values << QString::number(std::bit_cast<float>(qFromLittleEndian<quint32>(reply.constData() + i)), 'g', 8);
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
    const bool special = bytes.startsWith(QByteArray(7, char(0xff)));
    if (special && quint8(bytes.back()) == 0xfc)
        ownsMotor = true;
    legacyRequest(0, bytes, false);
    if (special && quint8(bytes.back()) == 0xfd)
        ownsMotor = false;
    if (special && quint8(bytes.back()) == 0xff)
        ended = true;
}

void Session::sendTarget() {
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

bool Session::isHeartbeat(const Frame &f) const {
    return f.ext && f.fd == proto.fd && int((f.id >> 2) & 255) == proto.node && ((f.id >> 18) & 255) == 0x48 &&
           f.data.size() >= 8;
}

bool Session::heartbeatFresh(Clock::time_point now) const {
    return heartbeat != Clock::time_point{} && now - heartbeat <= 500ms;
}

bool Session::controlFeedbackValid(int selected) const {
    // A delayed poll keeps its last value until the normal telemetry timeout. A non-finite reply is invalid now.
    if ((selected == 0 || selected == 1) && !std::isfinite(latest.value("pos").toDouble(qQNaN())))
        return false;
    if ((selected == 0 || selected == 2) && !std::isfinite(latest.value("vel").toDouble(qQNaN())))
        return false;
    return true;
}

bool Session::driveHealthy(Clock::time_point now) const {
    return now - lastDrive <= 300ms && heartbeatFresh(now) && axis == 8 && faultSummary == 0 &&
           latest.value("fault").toInt(-1) == 0 && controlFeedbackValid(mode);
}

void Session::traceFrame(const Frame &f, const char *direction) {
    if (!trace)
        return;
    auto time = QDateTime::currentMSecsSinceEpoch();
    if (f.receivedAt != Clock::time_point{})
        time -= std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - f.receivedAt).count();
    output("frame", {{"dir", direction},
                     {"id", QString::number(f.id, 16)},
                     {"timeMs", time},
                     {"data", QString::fromLatin1(f.data.toHex(' '))}});
}

Session::Session(BufferedChannel &b, int node, bool fd, std::atomic_bool &exitFlag, const std::atomic_bool &cancelFlag,
                 Publish publish)
    : proto{.bus = b, .node = node, .fd = fd, .endpoints = {}, .limits = {}}, bus(b), ended(exitFlag),
      interruptWait(cancelFlag), output(std::move(publish)) {
    bus.observeTx = [this](const Frame &f) { traceFrame(f, "TX"); };
    bus.observe = [this](const Frame &f) {
        traceFrame(f, "RX");
        observeQuery(f);
        if (!isHeartbeat(f))
            return;
        heartbeat = f.receivedAt;
        axis = quint8(f.data[1]) >> 4;
        faultSummary = quint8(f.data[0]) & 31;
    };
}

void Session::stop(bool emergency) {
    driving = false;
    target.clear();
    if (legacy)
        legacyRequest(6, QByteArray(1, 2), false);
    else if (!boot)
        proto.send(emergency ? 0 : 3, emergency ? 0xc0 : 0x63, QByteArray(8, 0), 0, emergency ? 255 : proto.node);
    ownsMotor = false;
}

void Session::connectMotor(QByteArray b) {
    if (b.isEmpty()) {
        bus.flush();
        b = proto.query(0x46).data;
    }
    require(b.size() >= 8, "版本回包长度无效");
    proto.firmware = u32(QByteArrayView(b).sliced(4));
    // On FD, the manufacturer appends a 64-bit chip serial to the HW/FW pair.
    deviceInfo = b.left(proto.fd && b.size() >= 16 ? 16 : 8);
    output("version", {{"hw", version(u32(deviceInfo))}, {"fw", version(proto.firmware)}});
    proto.describe();
    proto.gear = proto.read("config.gr").toDouble();
    require(std::isfinite(proto.gear) && proto.gear > 0, "减速比无效");
    setWatches({});
    QJsonArray list;
    for (const auto &ep : proto.endpoints)
        list.append(ep);
    output("ready", {{"endpoints", list}, {"gear", proto.gear}, {"calibrated", proto.read("config.pre_calibrated")}});
}

void Session::sample() {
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
    require(e.size() >= 8 && e[0] == 5, "故障回包无效");
    latest["fault"] = int(u32(QByteArrayView(e).sliced(4)));
    publishSample(Clock::now());
    require(!ended && !interruptWait, "操作已中断");
    require(heartbeatFresh(Clock::now()), "未收到近期心跳，请检查心跳配置");
    require(faultSummary == 0, "设备心跳报告故障");
}

void Session::start(int selected, const QJsonObject &values) {
    require(!driving, "请先停止当前指令");
    proto.loadLimits();
    require(proto.read("config.pre_calibrated") == "true", "设备尚未校准");
    require(proto.limits["can_timeout"] >= 30, "连续控制需要已启用的设备超时保护（至少 30 ms）");
    sample();
    require(axis == 1 && latest["fault"].toInt() == 0, "请确认关节空闲且无故障");
    require(controlFeedbackValid(selected), "控制模式所需的位置或速度反馈无效，未使能电机");
    group = values["group"].toBool();
    require(!group || (proto.node < 8 && selected < 4), "掩码广播支持节点 1–7 及 MIT、位置、速度、力矩模式");
    mode = selected;
    target = proto.control(mode, values);
    activeMitRange = mode == 0 ? proto.mitPositionRange(values) : 0;
    const auto enableAt = Clock::now();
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
                    if (!isHeartbeat(f) || f.receivedAt < enableAt)
                        return false;
                    require(faultSummary == 0, "使能过程中设备报告故障");
                    return axis == 8;
                },
                10);
            break;
        } catch (const CanTimeout &) {
        }
    }
    lastDrive = Clock::now();
    require(!ended && !interruptWait && driveHealthy(lastDrive), "使能已取消或设备反馈异常");
    driving = true;
    sendTarget();
}

void Session::runCommand(QJsonObject c) {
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
    require(!ended && !interruptWait, "操作已中断");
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
    require(!boot || op == "upgrade", "当前处于 Bootloader 模式");
    if (op == "start") {
        start(c["mode"].toInt(-1), c["values"].toObject());
        return;
    }
    if (op == "update") {
        require(driving && c["mode"].toInt(-1) == mode, "连续控制未运行或模式已改变");
        const auto values = c["values"].toObject();
        require(mode != 0 || proto.mitPositionRange(values) == activeMitRange, "更改 MIT 位置量程前请先停止连续控制");
        target = proto.control(mode, values);
        return;
    }
    require(!driving, "请先停止连续控制");
    if (op == "read" || op == "write") {
        QString result = op == "read" ? proto.read(name) : proto.write(name, value);
        output("value", {{"name", name}, {"value", result}});
        if (op == "write" && name == "config.can_id")
            output("node", {{"value", proto.node}});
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
        if (mayRestartDevice(name))
            ended = true;
    } else if (op == "backup" || op == "restore") {
        QJsonObject values = c["values"].toObject(), backup;
        if (op == "restore") {
            require(!values.isEmpty(), "备份没有可恢复的参数");
            for (const auto &key : values.keys()) {
                auto ep = proto.ep(key);
                require(key.startsWith("config.") && ep["access"] == "rw" && values[key].isString(),
                        "备份含不适用端点 " + key);
                encodeEndpointWrite(key, ep, values[key].toString());
                if (key == "config.can_id")
                    checkedNodeId(values[key].toString());
            }
        }
        for (auto i = proto.endpoints.cbegin(); i != proto.endpoints.cend(); ++i) {
            require(!ended && !interruptWait, "操作已中断");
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
        else if (values.contains("config.can_id")) {
            require(!ended && !interruptWait, "操作已中断");
            proto.write("config.can_id", values["config.can_id"].toString());
            output("node", {{"value", proto.node}});
        }
    } else if (op == "upgrade") {
        const bool recovery = boot;
        require(!c.contains("sha256") || c.value("sha256").toString().size() == 64, "固件 SHA-256 格式无效");
        auto image = firmwareImage(c["path"].toString(), c.value("sha256").toString());
        if (!boot) {
            require(deviceInfo.size() >= 8 && version(u32(deviceInfo)) == Cba03::hardware,
                    "硬件版本与 CBA03 4.2.89 不符，已取消升级");
            sample();
            require(axis == 1 && latest["fault"].toInt() == 0, "升级前请停止电机");
            if (!proto.query(0x46).data.startsWith(deviceInfo)) {
                // The cached descriptor and ownership belonged to the previous device.
                ownsMotor = false;
                proto.endpoints.clear();
                throw DeviceChanged{};
            }
            require(!ended && !interruptWait && heartbeatFresh(Clock::now()) && axis == 1 && faultSummary == 0,
                    "设备状态已改变，未进入 Bootloader");
            proto.action("action.enter_bootloader_mode");
            std::this_thread::sleep_for(800ms);
        }
        boot = true;
        output("bootentered", {});
        bus.speed(500000, 0);
        upgrade(bus, image, [this](QString s) { output("progress", {{"text", s}}); }, recovery);
        output("flashed", {});
        ended = true;
    } else
        throw std::runtime_error("未知操作");
}
