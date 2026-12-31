#include "adapter_channel.h"

// Only the test link process links this adapter. All session, framing and protocol code is shared with Studio.
class SimulatedAdapter final : public AdapterChannel {
    QByteArray descriptor;
    QMap<int, QByteArray> defaults;
    QMap<int, QMap<int, QByteArray>> devices;
    QMap<QString, int> ids;

  public:
    explicit SimulatedAdapter(std::function<bool()> cancel) : AdapterChannel(std::move(cancel)) {
        QJsonArray endpoints;
        auto add = [&](QString name, QString type, QString access, QString value) {
            int id = endpoints.size() + 1;
            endpoints.append(QJsonObject{{"id", id}, {"name", name}, {"type", type}, {"access", access}});
            ids.insert(name, id);
            defaults.insert(id, type == "function" ? QByteArray{} : encodeValue(type, value));
        };
        add("config.can_id", "int32", "rw", "1");
        add("config.gr", "float", "rw", "9");
        add("config.pre_calibrated", "bool", "r", "true");
        add("telemetry.test", "float", "r", "2.5");
        for (auto key : {"i_max", "v_max", "p_max", "kp_max", "kd_max", "kt", "can_timeout"})
            add("config." + QString(key), "float", "r", "100");
        add("telemetry.position", "float", "r", "0");
        add("telemetry.mode", "int32", "r", "0");
        add("telemetry.fault", "uint32", "r", "0");
        for (auto name : {"action.clear_fault", "action.motor_mode", "action.idle_mode"})
            add(name, "function", "w", "");
        descriptor = QJsonDocument(endpoints).toJson(QJsonDocument::Compact);
    }
    int open(int nominal, int data, bool, int) override { return data ? data : nominal; }
    void speed(int, int) override {}
    void shutdown() override {}
    void send(Frame f) override {
        if (observeTx)
            observeTx(f);
        if (!f.ext) {
            if ((f.id >> 7) == 5)
                enqueue({(15u << 7) | (f.id & 127), encodeValue("float", "1") + encodeValue("float", "0"), false});
            return;
        }
        int type = (f.id >> 18) & 255;
        const auto node = (f.id >> 10) & 255;
        const auto master = (f.id >> 2) & 255;
        const int mode = ids["telemetry.mode"];
        if (type == 0xc0 && node == 255) {
            for (auto &device : devices)
                device[mode] = encodeValue("int32", "0");
            return;
        }
        if (!devices.contains(node)) {
            devices.insert(node, defaults);
            devices[node][ids["config.can_id"]] = encodeValue("int32", QString::number(node));
        }
        auto &values = devices[node];
        auto reply = [&](int kind, QByteArray bytes) {
            enqueue(
                {(4u << 26) | (quint32(kind) << 18) | (master << 10) | (node << 2) | (f.id & 3), bytes, true, f.fd});
        };
        auto heartbeat = [&] {
            QByteArray data(8, 0);
            const int axis = values[mode] == encodeValue("int32", "2") ? 8 : 1;
            data[1] = char(axis << 4);
            enqueue({(6u << 26) | (0x48u << 18) | (master << 10) | (node << 2), data, true, f.fd});
        };
        if (type == 0x62 || type == 0x63) {
            values[mode] = encodeValue("int32", type == 0x62 ? "2" : "0");
            heartbeat();
        } else if (type == 0x46)
            reply(type, be32(0x040259) + be32(0x010007) + (f.fd ? be32(1) + be32(node) : QByteArray()));
        else if (type == 0x24) {
            QByteArray meta(8, 0);
            qToLittleEndian(quint32(descriptor.size()), meta.data() + 2);
            qToLittleEndian(descriptorCrc(descriptor), meta.data() + 6);
            reply(0x25, meta);
            for (int i = 0; i < descriptor.size(); i += 6) {
                QByteArray header(2, 0);
                qToLittleEndian(quint16(i), header.data());
                reply(0x25, header + descriptor.mid(i, 6));
            }
        } else if (type == 0x20 || type == 0x21) {
            int id = qFromBigEndian<quint16>(f.data.constData() + 1);
            if (id == ids["action.motor_mode"] || id == ids["action.idle_mode"])
                values[mode] = encodeValue("int32", id == ids["action.motor_mode"] ? "2" : "0");
            else if (type == 0x21)
                values[id] = f.data.mid(4);
            reply(type, f.data.left(4) + values.value(id));
        } else if (type == 0 || type == 1) {
            reply(type, QByteArray::fromHex("8000800080021919"));
        } else if (type == 0x41) {
            heartbeat();
            reply(type, floating(1) + floating(0));
        } else if (type == 0x45)
            reply(type, QByteArray::fromHex("0500000000000000"));
        else if (type == 0x42 || type == 0x43 || type == 0x44 || type == 0x47)
            reply(type, floating(2.5) + floating(0));
    }
};
std::unique_ptr<AdapterChannel> makeAdapter(std::function<bool()> cancel) {
    return std::make_unique<SimulatedAdapter>(std::move(cancel));
}
