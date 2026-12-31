#include "protocol.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>
void Protocol::send(int pri, int type, QByteArray data, int sequence, int dest) {
    quint32 id = (quint32(pri) << 26) | (quint32(type) << 18) | (quint32(dest < 0 ? node : dest) << 10) | (254u << 2) |
                 (sequence & 3);
    bus.send({id, std::move(data), true, fd});
}
bool Protocol::isReply(const Frame &f, int type, int sequence) const {
    return f.ext && f.fd == fd && int((f.id >> 18) & 255) == type && int((f.id >> 2) & 255) == node &&
           ((f.id >> 10) & 255) == 254 && (sequence < 0 || int(f.id & 3) == sequence);
}
Frame Protocol::receive(int type, int sequence, int timeout) {
    return bus.wait([&](const Frame &f) { return isReply(f, type, sequence); }, timeout);
}
Frame Protocol::query(int type, QByteArray payload) {
    for (int attempt = 0;; ++attempt) {
        // Sequence zero is reserved for asynchronous telemetry polling.
        seq = 1 + seq % 3;
        send(5, type, payload.leftJustified(8, 0), seq);
        try {
            return receive(type, seq);
        } catch (const CanTimeout &) {
            if (attempt == 2)
                throw;
        }
    }
}
quint16 descriptorCrc(QByteArrayView b) {
    quint16 crc = 0x1337;
    for (auto x : b) {
        crc ^= quint16(quint8(x)) << 8;
        for (int i = 0; i < 8; i++)
            crc = (crc & 0x8000) ? (crc << 1) ^ 0x3d65 : crc << 1;
    }
    return crc;
}
void Protocol::describe() {
    endpoints.clear();
    QByteArray json;
    int total = 0;
    quint16 crc = 0;
    auto request = [&] {
        QByteArray b(4, 0);
        qToLittleEndian(quint32(json.size()), b.data());
        bus.flush();
        send(4, 0x24, b);
        // In-flight chunks can follow a new request. Even the first JSON chunk has offset zero.
        auto meta =
            bus.wait(
                   [&](const Frame &f) {
                       if (!isReply(f, 0x25, -1) || f.data.size() < 8 || qFromLittleEndian<quint16>(f.data) != 0)
                           return false;
                       auto length = qFromLittleEndian<quint32>(f.data.constData() + 2);
                       return length > 16 && length <= 65536;
                   },
                   2500)
                .data;
        int n = int(qFromLittleEndian<quint32>(meta.data() + 2));
        quint16 c = qFromLittleEndian<quint16>(meta.data() + 6);
        require(!total || (n == total && c == crc), "端点表长度或版本发生变化");
        total = n;
        crc = c;
        json.reserve(total);
    };
    // Missing headers and final chunks cannot be detected by an offset gap.
    constexpr int maxRetries = 4;
    for (int retry = 0; !total || json.size() < total; ++retry) {
        require(retry <= maxRetries, "描述符传输丢帧，请重新连接");
        try {
            request();
            while (json.size() < total) {
                const auto b = receive(0x25, -1, 2500).data;
                require(b.size() > 2, "描述符分片过短");
                int offset = qFromLittleEndian<quint16>(b.constData());
                if (offset < json.size())
                    continue;
                if (offset > json.size())
                    break;
                json.append(b.constData() + 2, std::min(b.size() - 2, total - json.size()));
            }
        } catch (const CanTimeout &) {
            if (retry == maxRetries)
                throw;
        }
    }
    require(descriptorCrc(json) == crc, "端点表 CRC 校验失败");
    const auto list = QJsonDocument::fromJson(json).array();
    QMap<QString, QJsonObject> found;
    QSet<int> ids;
    ids.reserve(list.size());
    for (auto v : list) {
        const auto o = v.toObject();
        if (!o.contains("id"))
            continue;
        const auto name = o["name"].toString(), type = o["type"].toString(), access = o["access"].toString();
        const int id = o["id"].toInt(-1);
        require(!name.isEmpty() && !type.isEmpty() && id > 0 && id <= std::numeric_limits<quint16>::max(),
                "端点名称、编号或类型无效");
        require(access == "w" || ((access == "r" || access == "rw") && type != "function" && type != "void"),
                "端点权限无效");
        require(!ids.contains(id) && !found.contains(name), "端点名称或编号重复");
        ids.insert(id);
        found.insert(name, o);
    }
    require(found.contains("config.can_id"), "设备未提供 robot_mc 端点表");
    endpoints = std::move(found);
}
QJsonObject Protocol::ep(const QString &name) const {
    const auto it = endpoints.constFind(name);
    if (it == endpoints.cend())
        throw std::runtime_error(("当前固件无端点 " + name).toStdString());
    return it.value();
}
int endpointWidth(const QString &t) {
    if (t == "bool" || t == "int8" || t == "uint8")
        return 1;
    if (t == "int16" || t == "uint16")
        return 2;
    if (t == "float" || t == "int32" || t == "uint32")
        return 4;
    if (t == "double" || t == "int64" || t == "uint64")
        return 8;
    return 0;
}
static int width(const QString &type) {
    const int size = endpointWidth(type);
    require(size > 0, "不支持该端点类型");
    return size;
}
QByteArray encodeValue(QString t, QString v) {
    int n = width(t);
    v = v.trimmed();
    quint64 bits = 0;
    bool ok = false;
    if (t == "float" || t == "double") {
        double x = v.toDouble(&ok);
        require(ok && std::isfinite(x), "请输入有限数值");
        if (t == "float")
            bits = floatBits(x);
        else
            bits = std::bit_cast<quint64>(x);
    } else if (t == "bool") {
        require(QStringList{"true", "false", "1", "0"}.contains(v), "布尔值应为 true/false 或 1/0");
        bits = v == "true" || v == "1";
    } else if (t.startsWith("uint")) {
        bits = v.toULongLong(&ok, 0);
        require(ok && !v.startsWith('-') && (n == 8 || bits < (1ULL << (n * 8))), "无符号整数越界");
    } else {
        qint64 val = v.toLongLong(&ok, 0);
        require(ok && (n == 8 || (val >= -(1LL << (n * 8 - 1)) && val < (1LL << (n * 8 - 1)))), "有符号整数越界");
        bits = quint64(val);
    }
    QByteArray b(8, 0);
    qToLittleEndian(bits, b.data());
    return b.left(n);
}
QString decodeValue(QString t, QByteArrayView b) {
    int n = width(t);
    require(b.size() == n, "参数应答长度错误");
    quint64 v = 0;
    std::memcpy(&v, b.data(), n);
    v = qFromLittleEndian(v);
    if (t == "float")
        return QString::number(std::bit_cast<float>(quint32(v)), 'g', 9);
    if (t == "double")
        return QString::number(std::bit_cast<double>(v), 'g', 17);
    if (t == "bool")
        return v ? "true" : "false";
    if (t.startsWith("uint"))
        return QString::number(v);
    if (n < 8 && (v & (1ULL << (8 * n - 1))))
        v |= (~0ULL) << (8 * n);
    return QString::number(qint64(v));
}
static QByteArray endpointReply(Protocol &protocol, int id) {
    // The sequence is only two bits wide. A late reply can share it with the next request.
    return protocol.bus
        .wait(
            [&](const Frame &f) {
                return protocol.isReply(f, 0x20, protocol.seq) && f.data.size() >= 4 &&
                       qFromBigEndian<quint16>(f.data.constData() + 1) == id;
            },
            700)
        .data;
}

QString Protocol::read(const QString &name) {
    auto o = ep(name);
    auto t = o["type"].toString();
    require(t != "function" && t != "void" && o["access"].toString().contains('r'), "此端点不可读取");
    QByteArray value;
    int size = width(t);
    int id = o["id"].toInt();
    while (value.size() < size) {
        int want = qMin(fd ? 8 : 4, int(size - value.size()));
        const auto request = QByteArray(1, 0) + be16(id) + char(want) + be32(value.size());
        QByteArray b;
        for (int attempt = 0;; ++attempt) {
            seq = 1 + (seq % 3);
            send(4, 0x20, request, seq);
            try {
                b = endpointReply(*this, id);
                break;
            } catch (const CanTimeout &) {
                if (attempt == 2)
                    throw std::runtime_error(("读取超时：" + name).toStdString());
            }
        }
        require(b.size() >= 4 + want && quint8(b.at(3)) == want, "读取失败：" + name);
        value.append(b.constData() + 4, want);
    }
    return decodeValue(t, value);
}
int checkedNodeId(const QString &value) {
    bool ok = false;
    const int node = value.toInt(&ok, 0);
    require(ok && node >= 1 && node <= 127, "节点号须为 1 至 127");
    return node;
}
QByteArray encodeEndpointWrite(const QString &name, const QJsonObject &endpoint, const QString &value) {
    const auto type = endpoint["type"].toString();
    require(type != "function" && type != "void" && endpoint["access"].toString().contains('w'), "端点不可写入");
    const auto encoded = encodeValue(type, value);
    const auto low = endpoint["min"], high = endpoint["max"];
    if (name != "config.gr" && !low.isDouble() && !high.isDouble())
        return encoded;
    // Compare at wire precision. A value read back at a float32 limit can differ from its JSON decimal.
    auto wire = [&](double number) { return type == "float" ? double(float(number)) : number; };
    const double number = type == "bool" ? double(encoded[0] != 0) : wire(decodeValue(type, encoded).toDouble());
    require(name != "config.gr" || number > 0, "减速比必须大于零");
    require((!low.isDouble() || number >= wire(low.toDouble())) &&
                (!high.isDouble() || number <= wire(high.toDouble())),
            name + " 超出设备声明的参数范围");
    return encoded;
}
QString Protocol::write(const QString &name, const QString &value) {
    const auto o = ep(name);
    const auto type = o["type"].toString();
    const auto encoded = encodeEndpointWrite(name, o, value);
    const auto id = o["id"].toInt();
    const int newNode = name == "config.can_id" ? checkedNodeId(value) : node;
    const auto header = be16(id) + char(encoded.size());
    auto data = encoded;
    if (!fd && data.size() > 4) {
        send(4, 0x21, QByteArray(1, char(0x80)) + header + data.left(4));
        data.remove(0, 4);
    }
    send(4, 0x21, QByteArray(1, 0) + header + data);
    const bool readable = o["access"].toString().contains('r');
    try {
        auto ack = bus.wait(
            [&](const Frame &f) {
                int src = (f.id >> 2) & 255;
                return f.ext && f.fd == fd && ((f.id >> 18) & 255) == 0x21 && ((f.id >> 10) & 255) == 254 &&
                       (src == node || src == newNode) && f.data.size() >= 4 &&
                       qFromBigEndian<quint16>(f.data.constData() + 1) == id;
            },
            700);
        node = (ack.id >> 2) & 255;
    } catch (const CanTimeout &) {
        // Older firmware can apply a write with a malformed ACK. Never retry a write or guess a new node.
        if (!readable || newNode != node)
            throw;
    }
    if (!readable)
        return "已发送，端点只写";
    auto actual = read(name);
    if (name == "config.gr") {
        gear = actual.toDouble();
        require(std::isfinite(gear) && gear > 0, "减速比无效");
    }
    require(encodeValue(type, actual) == encoded, "写后读回不一致，设备实际值 " + actual);
    return actual;
}
bool mayRestartDevice(const QString &action) {
    return action.contains("reboot") || action.contains("bootloader") || action.contains("dfu") ||
           action == "action.reset_config" || action == "action.erase_config";
}
void Protocol::action(const QString &name) {
    auto o = ep(name);
    require(o["type"] == "function" || o["type"] == "void", "所选端点不是动作");
    seq = 1 + (seq % 3);
    const int id = o["id"].toInt();
    send(4, 0x20, QByteArray(1, 0) + be16(id) + QByteArray(5, 0), seq);
    // Reboot and bootloader transitions can remove the responding node immediately.
    if (!mayRestartDevice(name))
        endpointReply(*this, id);
}
void Protocol::loadLimits() {
    auto measured = [&](const QString &key) {
        bool ok = false;
        const double value = read("config." + key).toDouble(&ok);
        if (!ok || !std::isfinite(value) || value < 0)
            throw std::runtime_error(("实机控制参数无效：config." + key).toStdString());
        return value;
    };
    for (auto key : {"gr", "i_max", "v_max", "p_max", "kp_max", "kd_max", "kt", "can_timeout"})
        limits[key] = measured(key);
    gear = limits["gr"];
    require(gear > 0, "减速比无效");
    // Some firmware builds with the same revision differ in whether this endpoint exists.
    limits["tau"] = endpoints.contains("config.mit_tau_max") ? measured("mit_tau_max") : 0;
    if (limits["tau"] == 0)
        limits["tau"] = limits["i_max"] * limits["kt"] * gear;
    require(limits["tau"] <= std::numeric_limits<float>::max(), "实机力矩量程无效");
}
double Protocol::mitPositionRange(const QJsonObject &values) const {
    const double configured = limits.value("p_max");
    if (configured > 0)
        return configured;
    // Unreleased 1.0.7 images exist with both scales and the same descriptor CRC.
    if (firmware > 0 && firmware <= 0x010006)
        return 1;
    const auto range = values.value("mitRange").toDouble();
    require(range == 1 || range == 12.5, "请按本机固件构建选择 MIT 无软限位量程");
    return range;
}
QByteArray Protocol::control(int mode, const QJsonObject &v) {
    auto number = [&](const char *key) {
        const auto field = v.value(QLatin1StringView(key));
        require(field.isDouble() && std::isfinite(field.toDouble()), "控制指令缺少有效数值");
        return field.toDouble();
    };
    require(std::isfinite(gear) && gear > 0, "实机减速比无效");
    if (mode == 1 || mode == 2) {
        const double current = number("i");
        require(current >= 0 && current <= limits["i_max"], "限流超出实机范围");
        if (mode == 2)
            return floating(number("v")) + floating(current);
        const double p = number("p"), rpm = number("rpm");
        require(rpm > 0 && rpm <= 32767, "位置控制需要正的 RPM 限速");
        if (fd)
            return floating(p) + floating(rpm) + floating(current);
        require(current <= 3276.7 && qRound(rpm) > 0, "经典 CAN 限幅无法表示");
        return floating(p) + be16(qRound(rpm)) + be16(qRound(current * 10));
    }
    if (mode == 3) {
        const double torque = number("tau");
        require(std::abs(torque) <= limits["tau"], "目标力矩超出实机量程");
        return floating(torque / gear);
    }
    if (mode == 4) {
        const double amps = number("amps");
        require(std::abs(amps) <= limits["i_max"], "目标电流超出实机限幅");
        return floating(amps);
    }
    require(mode == 0, "未知模式");
    auto quant = [](double x, double lo, double hi, int bits) {
        require(std::isfinite(hi) && hi > lo && x >= lo && x <= hi, "MIT 目标超出当前固件量程");
        return quint64(qRound64((x - lo) / (hi - lo) * ((1u << bits) - 1)));
    };
    const double pm = mitPositionRange(v);
    double vm = limits["v_max"] > 0 ? limits["v_max"] : 1.0;
    auto gain = [&](double value, double limit) {
        // A zero configured gain still admits zero, encoded as zero in the firmware's unit-width field.
        return limit == 0 && value == 0 ? quint64(0) : quant(value, 0, limit, 12);
    };
    quint64 pack = quant(number("p"), -pm, pm, 16) << 48 | quant(number("v"), -vm, vm, 12) << 36 |
                   gain(number("kp"), limits["kp_max"]) << 24 | gain(number("kd"), limits["kd_max"]) << 12 |
                   quant(number("tau"), -limits["tau"], limits["tau"], 12);
    QByteArray bytes(8, 0);
    qToBigEndian(pack, bytes.data());
    return bytes;
}
