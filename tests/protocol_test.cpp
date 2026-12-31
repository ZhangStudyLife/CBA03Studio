#include "protocol.h"
#include <deque>
#include <iostream>

class SimulatedBus final : public Channel {
  public:
    std::function<void(const Frame &)> onSend;
    std::deque<Frame> replies;
    void send(Frame f) override { onSend(f); }
    Frame wait(const std::function<bool(const Frame &)> &match, int) override {
        while (!replies.empty()) {
            auto f = replies.front();
            replies.pop_front();
            if (match(f))
                return f;
        }
        throw CanTimeout();
    }
    void speed(int, int) override {}
    void flush() override { replies.clear(); }
};

void expectRejected(const std::function<void()> &request, const char *reason) {
    try {
        request();
    } catch (const std::runtime_error &) {
        return;
    }
    throw std::runtime_error(reason);
}

void controlTest() {
    SimulatedBus bus;
    Protocol protocol{bus, 1, 0, false};
    protocol.gear = 9;
    protocol.firmware = 0x010005;
    protocol.limits = {{"p_max", 0}, {"v_max", 20}, {"kp_max", 100}, {"kd_max", 5}, {"i_max", 10}, {"tau", 9}};
    QJsonObject target = {{"p", 1}, {"v", 0}, {"kp", 0}, {"kd", 0}, {"tau", 0}, {"rpm", 20}, {"i", 2}};
    require(protocol.control(0, target).toHex() == "ffff800000000800", "1.0.5 MIT 位置量程错误");
    protocol.firmware = 0x010007;
    expectRejected([&] { protocol.control(0, target); }, "ambiguous firmware silently chose an MIT scale");
    target["mitRange"] = 1.0;
    require(protocol.control(0, target).toHex() == "ffff800000000800", "older 1.0.7 MIT scale");
    target["p"] = 12.5;
    target["mitRange"] = 12.5;
    require(protocol.control(0, target).toHex() == "ffff800000000800", "新版 MIT 位置量程错误");
    target["p"] = 90;
    require(protocol.control(1, target).toHex() == "42b4000000140014", "Classic CSP 大端编码错误");
    protocol.fd = true;
    require(protocol.control(1, target).toHex() == "42b4000041a0000040000000", "FD CSP 编码错误");
    target["v"] = -60;
    require(protocol.control(2, target) == floating(-60) + floating(2), "速度编码错误");
    target["tau"] = 9;
    require(protocol.control(3, target) == floating(1), "输出轴力矩换算错误");
    target["amps"] = -2;
    require(protocol.control(4, target) == floating(-2), "电流编码错误");
    target["p"] = 1e100;
    expectRejected([&] { protocol.control(1, target); }, "CSP accepted a position outside float32");
    target["v"] = "bad";
    expectRejected([&] { protocol.control(2, target); }, "CSV treated invalid velocity as zero");
    expectRejected([&] { protocol.control(4, {}); }, "missing current became zero");
}

void measuredLimitsTest() {
    SimulatedBus bus;
    Protocol protocol{bus, 1, 0, false};
    protocol.firmware = 0x010106;
    QMap<int, QByteArray> values;
    auto parameter = [&](QString name, QString value) {
        int id = values.size() + 1;
        protocol.endpoints["config." + name] = {{"id", id}, {"type", "float"}, {"access", "r"}};
        values[id] = encodeValue("float", value);
    };
    parameter("gr", "9");
    parameter("kt", "0.125");
    parameter("i_max", "4");
    parameter("v_max", "65");
    parameter("p_max", "0");
    parameter("kp_max", "0");
    parameter("kd_max", "0");
    parameter("can_timeout", "100");
    bus.onSend = [&](const Frame &f) {
        const int endpoint = qFromBigEndian<quint16>(f.data.constData() + 1);
        const auto id = (0x20u << 18) | (254u << 10) | (1u << 2) | (f.id & 3);
        bus.replies.push_back({id, f.data.left(4) + values.value(endpoint)});
    };
    protocol.loadLimits();
    require(protocol.limits["tau"] == 4.5, "missing torque endpoint did not use i_max * kt * gr");
    parameter("mit_tau_max", "5");
    protocol.loadLimits();
    require(protocol.limits["tau"] == 5, "explicit MIT full scale ignored");
    QJsonObject target{{"p", 12.5}, {"mitRange", 12.5}, {"v", 65}, {"kp", 0}, {"kd", 0}, {"tau", 5}};
    require(protocol.control(0, target).toHex() == "fffffff000000fff", "zero gains or explicit torque scale");
    target["kp"] = 0.1;
    expectRejected([&] { protocol.control(0, target); }, "nonzero gain despite a zero configured maximum");
    values[9] = encodeValue("float", "0");
    protocol.loadLimits();
    require(protocol.limits["tau"] == 4.5, "zero MIT full scale did not use i_max * kt * gr");
    values[9] = QByteArray::fromHex("0000807f");
    expectRejected([&] { protocol.loadLimits(); }, "non-finite measured scale accepted");
}

void endpointTest() {
    SimulatedBus bus;
    Protocol protocol{bus, 1, 0, false};
    const QByteArray value = QByteArray::fromHex("1032547698badcfe");
    const QString name = "system.serial_number";
    protocol.endpoints[name] = {{"id", 65}, {"type", "uint64"}, {"access", "r"}};
    int sends = 0;
    bus.onSend = [&](const Frame &f) {
        int offset = int(u32(QByteArrayView(f.data).sliced(4)));
        require(f.ext && int((f.id >> 18) & 255) == 0x20 && f.data.mid(1, 3).toHex() == "004104", "读取请求错误");
        if (++sends == 1)
            return;
        auto id = (4u << 26) | (0x20u << 18) | (254u << 10) | (1u << 2) | (f.id & 3);
        bus.replies.push_back({id, QByteArray::fromHex("0000420400000000")}); // Another endpoint, same sequence.
        bus.replies.push_back({id, f.data.left(4) + value.mid(offset, 4)});
    };
    require(protocol.read(name) == "18364758544493064720" && sends == 3, "经典 CAN 64 位分段与读超时重试错误");
    require(encodeValue("int16", "-257").toHex() == "fffe", "有符号小端值错误");
}

void writeVerificationTest() {
    SimulatedBus bus;
    Protocol protocol{bus, 1, 0, false};
    protocol.endpoints["config.gr"] = {{"id", 1}, {"type", "float"}, {"access", "rw"}};
    protocol.endpoints["config.can_id"] = {{"id", 2}, {"type", "int32"}, {"access", "rw"}};
    protocol.endpoints["command.test"] = {{"id", 3}, {"type", "float"}, {"access", "w"}};
    int writes = 0, reads = 0;
    bus.onSend = [&](const Frame &f) {
        if (((f.id >> 18) & 255) == 0x21) {
            ++writes;
            return; // Some firmware revisions apply the write but do not provide a valid ACK.
        }
        ++reads;
        const auto id = (0x20u << 18) | (254u << 10) | (1u << 2) | (f.id & 3);
        bus.replies.push_back({id, f.data.left(4) + encodeValue("float", "9")});
    };
    for (auto value : {"0", "-1"})
        expectRejected([&] { protocol.write("config.gr", value); }, "non-positive gear reached device");
    const QJsonObject current{{"id", 5}, {"access", "rw"}, {"type", "float"}, {"min", 0.001}, {"max", 0.012}};
    protocol.endpoints["config.test"] = current;
    for (auto value : {"0.0009", "0.0121"})
        expectRejected([&] { protocol.write("config.test", value); }, "out-of-range parameter reached device");
    for (auto value : {"0.001", "0.012"}) {
        const auto original = encodeValue("float", value);
        require(encodeEndpointWrite("config.test", current, decodeValue("float", original)) == original,
                "float32 boundary did not round trip");
    }
    require(!writes && !reads, "invalid write sent CAN frames");
    require(protocol.write("config.gr", "9") == "9" && protocol.gear == 9 && writes == 1 && reads == 1,
            "readback did not verify an unacknowledged write");
    expectRejected([&] { protocol.write("config.gr", "8"); }, "unverified value accepted");
    expectRejected([&] { protocol.write("command.test", "1"); }, "write-only endpoint accepted without ACK");
    expectRejected([&] { protocol.write("config.can_id", "2"); }, "unconfirmed node change accepted");
    require(protocol.node == 1 && writes == 4 && reads == 2, "retried a write or verified the wrong node");
}

void queryTest() {
    SimulatedBus bus;
    Protocol protocol{bus, 1, 3, false};
    bus.onSend = [&](const Frame &f) {
        const auto id = (5u << 26) | (0x45u << 18) | (254u << 10) | (1u << 2);
        bus.replies.push_back({id, QByteArray::fromHex("0500000000000000")}); // Earlier poll.
        bus.replies.push_back({id | (f.id & 3), QByteArray::fromHex("0500000000000001"), true, true});
        bus.replies.push_back({id | (f.id & 3), QByteArray::fromHex("0500000000000002")});
    };
    require(protocol.query(0x45, QByteArray(1, 5)).data.back() == 2, "stale or wrong-format fault reply");
}

void narrowNodeTest() {
    SimulatedBus bus;
    Protocol protocol{bus, 1, 0, false};
    protocol.endpoints["config.can_id"] = {{"id", 5}, {"type", "uint8"}, {"access", "rw"}};
    bus.onSend = [&](const Frame &f) {
        auto type = (f.id >> 18) & 255;
        auto id = (4u << 26) | (type << 18) | (254u << 10) | (7u << 2) | (f.id & 3);
        bus.replies.push_back({id, f.data.left(4) + char(7)});
    };
    require(protocol.write("config.can_id", "7") == "7" && protocol.node == 7,
            "node ID readback with 8-bit descriptor");
}

const QJsonObject nodeEndpoint{{"id", 1}, {"name", "config.can_id"}, {"type", "int32"}, {"access", "rw"}};
constexpr quint32 descriptorReply = (4u << 26) | (0x25u << 18) | (254u << 10) | (2u << 2);

void descriptorHeader(SimulatedBus &bus, const QByteArray &json, bool changed = false) {
    QByteArray meta(8, 0);
    qToLittleEndian(quint32(json.size()), meta.data() + 2);
    qToLittleEndian(quint16(descriptorCrc(json) + changed), meta.data() + 6);
    bus.replies.push_back({descriptorReply, meta});
}

void descriptorChunk(SimulatedBus &bus, const QByteArray &json, int offset) {
    QByteArray header(2, 0);
    qToLittleEndian(quint16(offset), header.data());
    bus.replies.push_back({descriptorReply, header + json.mid(offset, 6).leftJustified(6, 0)});
}

void descriptorValidationTest() {
    SimulatedBus bus;
    Protocol protocol{bus, 2, 0, false};
    QJsonObject extra{{"id", 2}, {"name", "config.gr"}, {"type", "float"}, {"access", "rw"}};
    bool corrupt = false;
    bus.onSend = [&](const Frame &) {
        const auto json = QJsonDocument(QJsonArray{nodeEndpoint, extra}).toJson(QJsonDocument::Compact);
        descriptorHeader(bus, json, corrupt);
        for (int i = 0; i < json.size(); i += 6)
            descriptorChunk(bus, json, i);
    };
    protocol.describe();
    require(protocol.endpoints.size() == 2, "valid endpoint table rejected");
    for (const auto &change : {QJsonObject{{"id", 1}}, QJsonObject{{"name", "config.can_id"}}, QJsonObject{{"id", 0}},
                               QJsonObject{{"id", 65537}}, QJsonObject{{"id", 1.5}}, QJsonObject{{"name", ""}},
                               QJsonObject{{"access", "wrong"}}, QJsonObject{{"type", "function"}}}) {
        const auto key = change.constBegin().key();
        const auto original = extra.value(key);
        extra[key] = change.value(key);
        expectRejected([&] { protocol.describe(); }, "unsafe endpoint mapping accepted");
        require(protocol.endpoints.isEmpty(), "failed refresh retained stale endpoint addresses");
        extra[key] = original;
    }
    corrupt = true;
    expectRejected([&] { protocol.describe(); }, "incorrect descriptor CRC accepted");
    corrupt = false;
    extra["type"] = "custom32";
    protocol.describe();
    int sent = 0;
    bus.onSend = [&](const Frame &) { ++sent; };
    expectRejected([&] { protocol.write("config.gr", "1"); }, "unknown type treated as integer");
    require(sent == 0, "unknown endpoint type reached the bus");
}

void descriptorResumeTest(bool changed) {
    SimulatedBus bus;
    Protocol protocol{bus, 2, 0, false};
    const auto json = QJsonDocument(QJsonArray{nodeEndpoint}).toJson(QJsonDocument::Compact);
    int requests = 0;
    bus.onSend = [&](const Frame &f) {
        const int offset = int(qFromLittleEndian<quint32>(f.data));
        require(++requests <= 2 && offset == (requests == 1 ? 0 : 6), "unexpected descriptor resume offset");
        if (requests == 2) {
            descriptorChunk(bus, json, 18); // Late data from the previous request.
            descriptorChunk(bus, json, 0);  // The first JSON chunk also starts with two zero bytes.
        }
        descriptorHeader(bus, json, changed && requests == 2);
        for (int i = offset; i < json.size(); i += 6)
            if (requests != 1 || i != 6)
                descriptorChunk(bus, json, i);
    };
    try {
        protocol.describe();
    } catch (const std::runtime_error &e) {
        if (!changed)
            throw;
        require(QString::fromUtf8(e.what()).contains("端点表长度或版本发生变化"), "wrong descriptor error");
        return;
    }
    require(!changed && requests == 2 && protocol.endpoints.contains("config.can_id"), "descriptor resume failed");
}

void descriptorTimeoutTest() {
    SimulatedBus bus;
    Protocol protocol{bus, 2, 0, false};
    const auto json = QJsonDocument(QJsonArray{nodeEndpoint}).toJson(QJsonDocument::Compact);
    const int finalOffset = int((json.size() - 1) / 6) * 6;
    QList<int> offsets;
    bus.onSend = [&](const Frame &f) {
        const int offset = int(qFromLittleEndian<quint32>(f.data));
        offsets << offset;
        if (offsets.size() == 1)
            return; // The descriptor header was lost.
        descriptorHeader(bus, json);
        for (int i = offset; i < json.size(); i += 6) {
            if (offsets.size() == 2 && i + 6 >= json.size())
                break; // The final chunk was lost, so no gap can be observed.
            descriptorChunk(bus, json, i);
        }
    };
    protocol.describe();
    require(offsets == QList<int>{0, 0, finalOffset} && protocol.endpoints.contains("config.can_id"),
            "descriptor timeouts did not resume from the last complete chunk");

    int attempts = 0;
    bus.onSend = [&](const Frame &) { require(++attempts <= 5, "unbounded descriptor retries"); };
    try {
        protocol.describe();
        throw std::runtime_error("accepted missing descriptor");
    } catch (const CanTimeout &) {
        require(attempts > 1, "lost header was not retried");
    }
}

int main() {
    try {
        controlTest();
        measuredLimitsTest();
        endpointTest();
        writeVerificationTest();
        queryTest();
        narrowNodeTest();
        descriptorValidationTest();
        descriptorResumeTest(false);
        descriptorResumeTest(true);
        descriptorTimeoutTest();
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
