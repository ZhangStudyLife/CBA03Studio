#include "session.h"
#include <iostream>

class RecordingBus final : public BufferedChannel {
  public:
    using BufferedChannel::BufferedChannel;
    using BufferedChannel::enqueue;
    QList<Frame> sent;
    void send(Frame f) override {
        sent.append(f);
        if (observeTx)
            observeTx(f);
    }
    void speed(int, int) override {}
};

void pollingTest() {
    std::atomic_bool ended = false, interrupted = false;
    RecordingBus bus([] { return false; });
    int samples = 0;
    QJsonObject last;
    Session s(bus, 1, false, ended, interrupted, [&](QString event, QJsonObject data) {
        if (event == "sample") {
            ++samples;
            last = data;
        }
    });
    s.proto.gear = 1;
    s.proto.endpoints["telemetry.torque"] = {{"id", 7}, {"type", "float"}, {"access", "r"}};
    s.proto.endpoints["telemetry.test"] = {{"id", 8}, {"type", "int16"}, {"access", "r"}};
    s.runCommand({{"op", "watch"}, {"names", QJsonArray{"telemetry.test"}}});
    bool respond = true;
    bus.observeTx = [&](const Frame &frame) {
        const auto type = (frame.id >> 18) & 255;
        const auto id = (type << 18) | (254u << 10) | (1u << 2);
        if (type != 0x20)
            bus.enqueue({id, frame.data});
        else if (respond) {
            auto value = frame.data[2] == 7 ? encodeValue("float", "2.5") : encodeValue("int16", "-25");
            bus.enqueue({id, frame.data.left(3) + char(value.size()) + value});
        }
    };
    for (int i = 0; i < 1001; ++i)
        s.poll();
    require(samples == 1000, "fast telemetry lost complete samples");
    require(last["torque"] == 2.5 && last["telemetry.torque"] == 2.5 && last["telemetry.test"] == -25,
            "watch decoding");
    // Control ticks may drain the CAN queue between the poll and the next selection change.
    bus.pump();
    s.proto.endpoints["telemetry.extra"] = {{"id", 9}, {"type", "int16"}, {"access", "r"}};
    s.runCommand({{"op", "watch"}, {"names", QJsonArray{"telemetry.test", "telemetry.extra"}}});
    s.poll();
    require(last["torque"] == 2.5 && last["telemetry.test"] == -25 && !last.contains("telemetry.extra"),
            "changing another watch dropped a fresh reading");
    respond = false;
    s.poll();
    s.poll();
    require(samples == 1003 && !last.contains("torque") && !last.contains("telemetry.torque") &&
                !last.contains("telemetry.test") && !last.contains("telemetry.extra"),
            "missed watch replies reused stale readings");
}

void preflightTest() {
    std::atomic_bool ended = false, interrupted = false;
    RecordingBus bus([] { return false; });
    Session s(bus, 1, false, ended, interrupted, [](QString, QJsonObject) {});
    int id = 0;
    for (auto key : {"gr", "i_max", "v_max", "p_max", "kp_max", "kd_max", "kt", "can_timeout"})
        s.proto.endpoints["config." + QString(key)] = {{"id", ++id}, {"type", "float"}, {"access", "r"}};
    s.proto.endpoints["config.pre_calibrated"] = {{"id", 9}, {"type", "bool"}, {"access", "r"}};
    auto heartbeat = [&](int axis, int flags) {
        QByteArray bytes(8, 0);
        bytes[0] = char(flags);
        bytes[1] = char(axis << 4);
        bus.enqueue({(6u << 26) | (0x48u << 18) | (1u << 2), bytes});
    };
    int flags = -1, subtype = 5, enables = 0, zeros = 0;
    bool queuedClosedLoop = false;
    QByteArray feedback(8, 0);
    bus.observeTx = [&](const Frame &frame) {
        const auto type = (frame.id >> 18) & 255;
        auto reply = [&](QByteArray bytes) {
            bus.enqueue({(type << 18) | (254u << 10) | (1u << 2) | (frame.id & 3), bytes});
        };
        if (type == 0x20) {
            const auto value =
                frame.data[2] == 9 ? QByteArray(1, 1) : encodeValue("float", frame.data[2] == 4 ? "0" : "100");
            reply(frame.data.left(4) + value);
        } else if (type == 0x45) {
            reply(QByteArray(1, char(subtype)).leftJustified(8, 0));
            if (queuedClosedLoop)
                heartbeat(8, 0); // Already queued before the enable request.
        } else if (type >= 0x41 && type <= 0x47) {
            if (type == 0x41 && flags >= 0)
                heartbeat(1, flags);
            reply(type == 0x41 ? feedback : QByteArray(8, 0));
        } else if (type == 0x62)
            ++enables;
        else if (type == 0x04 && frame.data == floating(0) && ++zeros == 2)
            heartbeat(8, 0);
    };
    QJsonObject target{{"p", 0.5}, {"mitRange", 1}, {"v", 0}, {"kp", 0},  {"kd", 0},
                       {"tau", 0}, {"amps", 1},     {"i", 1}, {"rpm", 10}};
    auto start = [&](int mode) { s.runCommand({{"op", "start"}, {"mode", mode}, {"values", target}}); };
    auto reject = [&](int mode) {
        try {
            start(mode);
        } catch (const std::runtime_error &) {
            require(enables == 0 && !s.ownsMotor, "failed preflight enabled the motor");
            return;
        }
        throw std::runtime_error("unsafe preflight accepted");
    };
    s.axis = 1;
    s.faultSummary = 0;
    s.heartbeat = Session::Clock::now() - std::chrono::seconds(2);
    reject(4); // Last known state is idle but no fresh heartbeat.
    flags = 1;
    reject(4); // Fault reported by heartbeat despite a clean query.
    flags = 0;
    subtype = 0;
    reject(4); // A motor-only response does not confirm the axis fault mask.
    subtype = 5;
    feedback = QByteArray::fromHex("7fc0000000000000"); // NaN position.
    reject(0);
    reject(1);
    feedback = QByteArray::fromHex("000000007f800000"); // Infinite velocity.
    reject(0);
    reject(2);
    feedback = QByteArray(8, 0);
    queuedClosedLoop = true;
    start(4);
    require(s.driving && enables == 1 && zeros == 2 && bus.sent.back().data == floating(1),
            "target issued before the post-enable heartbeat");
    require(s.driveHealthy(s.lastDrive) && !s.driveHealthy(s.lastDrive + std::chrono::milliseconds(301)),
            "UI pulse timeout");
    bus.enqueue({(0x45u << 18) | (254u << 10) | (1u << 2), QByteArray::fromHex("0500000000000080")});
    bus.pump();
    require(!s.driveHealthy(Session::Clock::now()), "fault query did not inhibit drive before the next heartbeat");
    s.stop();

    s.proto.firmware = 0x010007;
    zeros = 0;
    queuedClosedLoop = false;
    start(0);
    target["p"] = 0.25;
    s.runCommand({{"op", "update"}, {"mode", 0}, {"values", target}});
    target["mitRange"] = 12.5;
    try {
        s.runCommand({{"op", "update"}, {"mode", 0}, {"values", target}});
        throw std::logic_error("changed the active MIT scale");
    } catch (const std::runtime_error &e) {
        require(QString::fromUtf8(e.what()).contains("量程"), "unexpected live scale error");
    }
    heartbeat(8, 0);
    bus.pump();
    require(s.driveHealthy(Session::Clock::now()), "a delayed 0x41 invalidated previous finite feedback");
    bus.enqueue({(0x41u << 18) | (254u << 10) | (1u << 2), QByteArray::fromHex("ff80000000000000")});
    bus.pump();
    require(!s.driveHealthy(Session::Clock::now()), "infinite position did not stop MIT control");
    s.stop();

    zeros = 0;
    start(2);
    bus.enqueue({(0x41u << 18) | (254u << 10) | (1u << 2), QByteArray::fromHex("000000007fc00000")});
    bus.pump();
    require(!s.driveHealthy(Session::Clock::now()), "NaN velocity did not stop velocity control");
    s.stop();
}

void configurationTest() {
    RecordingBus bus([] { return false; });
    std::atomic_bool ended = false, interrupted = false;
    Session s(bus, 1, false, ended, interrupted, [](QString, QJsonObject) {});
    s.proto.endpoints["config.gr"] = {{"id", 1}, {"type", "float"}, {"access", "rw"}};
    s.proto.endpoints["config.can_id"] = {{"id", 2}, {"type", "int32"}, {"access", "rw"}};
    try {
        s.runCommand({{"op", "restore"}, {"values", QJsonObject{{"config.gr", "8"}, {"config.can_id", "0"}}}});
        throw std::logic_error("restore accepted a disabled CAN node");
    } catch (const std::runtime_error &) {
        require(bus.sent.isEmpty(), "restore changed parameters before validating the destination node");
    }
    s.proto.endpoints["config.i_max"] = {{"id", 4}, {"type", "float"}, {"access", "rw"}, {"min", 0}, {"max", 12}};
    for (const auto &values :
         {QJsonObject{{"config.gr", "-1"}}, QJsonObject{{"config.gr", "9"}, {"config.i_max", "13"}}}) {
        try {
            s.runCommand({{"op", "restore"}, {"values", values}});
            throw std::logic_error("restore accepted invalid drive limits");
        } catch (const std::runtime_error &) {
            require(bus.sent.isEmpty(), "restore started writing before all ranges were checked");
        }
    }
    for (auto name : {"action.reset_config", "action.erase_config"}) {
        ended = false;
        s.proto.endpoints[name] = {{"id", 3}, {"type", "function"}, {"access", "w"}};
        s.runCommand({{"op", "action"}, {"name", name}});
        require(ended, "session kept polling with pre-reset configuration");
    }
}

int main() {
    try {
        pollingTest();
        preflightTest();
        configurationTest();
        std::atomic_bool ended = false, interrupted = false;
        RecordingBus bus([] { return false; });
        QList<QString> events;
        Session s(bus, 3, true, ended, interrupted, [&](QString event, QJsonObject) { events.append(event); });
        s.proto.endpoints["telemetry.test"] = {{"id", 11}, {"type", "float"}, {"access", "r"}};
        auto idleBudget = s.pollInterval(50000);
        s.runCommand({{"op", "watch"}, {"names", QJsonArray{"telemetry.test", "telemetry.test", "config.gr"}}});
        require(s.pollInterval(50000) > idleBudget, "watch not included in bus load budget");
        s.runCommand({{"op", "trace"}, {"enabled", true}});
        interrupted = true;
        s.poll();
        require(bus.sent.isEmpty(), "cancelled poll sent a frame");
        interrupted = false;
        RecordingBus silentBus([] { return false; });
        Session silent(silentBus, 3, true, ended, interrupted, [](QString, QJsonObject) {});
        silent.poll();
        // One session is still handshaking while the other is already waiting for replies.
        QThread::msleep(2600);
        s.poll();
        require(bus.sent.size() == 7 && events.count("frame") == 7, "watch duplicated or query not traced");
        try {
            silent.poll();
            return 3;
        } catch (const std::runtime_error &e) {
            require(QString::fromUtf8(e.what()).contains("0x41"), "missing telemetry should time out");
        }
        auto last = bus.sent.last();
        require(last.data.toHex() == "00000b0400000000", "wrong endpoint on wire");
        s.boot = true;
        bus.sent.clear();
        for (auto op : {"read", "start", "update"}) {
            try {
                s.runCommand({{"op", op}});
                return 2;
            } catch (const std::runtime_error &e) {
                require(QString::fromUtf8(e.what()).contains("Bootloader"), "incorrect boot mode guard");
            }
        }
        require(bus.sent.isEmpty(), "application command on boot channel");
        s.boot = false;
        s.runCommand({{"op", "estop"}});
        require(((bus.sent.last().id >> 10) & 255) == 255 && ((bus.sent.last().id >> 18) & 255) == 0xc0,
                "broadcast stop address");
        s.driving = s.ownsMotor = true;
        bus.observeTx = [](const Frame &) { throw std::runtime_error("send failed"); };
        try {
            s.stop();
            return 4;
        } catch (const std::runtime_error &) {
            require(!s.driving && s.ownsMotor, "failed stop should suppress targets but allow shutdown to retry");
        }
        bus.observeTx = {};
        s.legacy = true;
        s.runCommand({{"op", "stop"}});
        require(!s.ownsMotor && !bus.sent.last().ext && bus.sent.last().data.toHex() == "02", "legacy stop encoding");
        s.runCommand({{"op", "legacy"}, {"opcode", 0}, {"hex", "FFFFFFFFFFFFFFFC"}});
        require(s.ownsMotor, "legacy packed enable did not take ownership");
        s.runCommand({{"op", "legacy"}, {"opcode", 0}, {"hex", "FFFFFFFFFFFFFFFD"}});
        require(!s.ownsMotor, "legacy packed disable retained ownership");
        const auto sent = bus.sent.size();
        for (const auto &command : {QJsonObject{{"op", "legacy"}, {"opcode", 5}, {"a", 1e100}, {"b", 1}},
                                    QJsonObject{{"op", "legacy"}, {"opcode", 1}, {"a", 1}}}) {
            try {
                s.runCommand(command);
                return 5;
            } catch (const std::runtime_error &) {
                require(bus.sent.size() == sent, "invalid legacy command reached the bus");
            }
        }
        s.runCommand({{"op", "legacy"}, {"opcode", 0}, {"hex", "FFFFFFFFFFFFFFFF"}});
        require(ended, "legacy reboot did not end the application session");
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
