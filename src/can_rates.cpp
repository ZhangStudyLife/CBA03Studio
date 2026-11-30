#include "can_rates.h"
#include <algorithm>

static bool supported(int rate, bool legacy = false) {
    return std::ranges::find(classicRates, rate) != std::end(classicRates) ||
           (!legacy && std::ranges::find(fdRates, rate) != std::end(fdRates));
}

int appListenRate(int selected, int saved, int adapterRate) {
    // Preserve a working bus. An FD controller at nominal 1M can receive both FD and Classic 1M frames.
    const int first = supported(adapterRate) ? adapterRate : selected;
    if (first != 1000000)
        return first;
    if (selected > 1000000 && supported(selected))
        return selected;
    return saved > 1000000 && supported(saved) ? saved : 5000000;
}

QList<int> connectionRates(int selected, int lastGood, bool legacy) {
    QList<int> rates;
    auto add = [&](int rate) {
        if (supported(rate, legacy) && !rates.contains(rate))
            rates.append(rate);
    };
    add(selected);
    add(lastGood);
    add(5000000);
    add(1000000);
    add(500000);
    for (int rate : fdRates)
        add(rate);
    for (int rate : classicRates)
        add(rate);
    return rates;
}

static QByteArray probeNode(Protocol &proto, bool legacy) {
    if (legacy) {
        // Opcode 5 reads the position and velocity variables.
        proto.bus.send({quint32((5 << 7) | proto.node), QByteArray::fromHex("0001"), false, false});
        return proto.bus
            .wait(
                [&](const Frame &r) {
                    return !r.ext && !r.fd && r.id == quint32((15 << 7) | proto.node) && r.data.size() == 8;
                },
                180)
            .data;
    }
    proto.seq = (proto.seq + 1) & 3;
    proto.send(5, 0x46, QByteArray(8, 0), proto.seq);
    return proto.bus
        .wait(
            [&](const Frame &r) { return proto.isReply(r, 0x46, proto.seq) && r.fd == proto.fd && r.data.size() >= 8; },
            180)
        .data;
}

DetectedRate detectRate(Protocol &proto, const QList<int> &rates, int active, bool legacy,
                        const std::function<void(int, bool)> &progress) {
    auto select = [&](int rate, bool listen) {
        progress(rate, listen);
        if (rate != active) {
            proto.bus.speed(rate > 1000000 ? 1000000 : rate, rate > 1000000 ? rate : 0);
            active = rate;
        }
        proto.bus.flush();
    };
    if (!legacy) {
        QList<int> listenRates{active};
        for (int rate : rates) {
            // Listen for Classic 1M without putting an FD bus into Classic-only mode.
            const int listenRate = rate == 1000000 ? appListenRate(rate, rates.first(), 0) : rate;
            if (!listenRates.contains(listenRate))
                listenRates.append(listenRate);
        }
        const int initial = active;
        for (int rate : listenRates) {
            select(rate, true);
            int wireRate = rate;
            int heartbeatNode = 0;
            try {
                const auto heartbeat = proto.bus.wait(
                    [](const Frame &f) {
                        const int source = (f.id >> 2) & 255;
                        return f.ext && ((f.id >> 18) & 255) == 0x48 && source > 0 && source < 128 &&
                               f.data.size() >= 8;
                    },
                    rate == initial ? 300 : 160);
                if (heartbeat.fd && rate <= 1000000)
                    continue;
                heartbeatNode = (heartbeat.id >> 2) & 255;
                wireRate = !heartbeat.fd && rate > 1000000 ? 1000000 : rate;
            } catch (const CanNoReply &) {
                if (rate != initial && rate != rates.first())
                    continue;
            }
            try {
                progress(wireRate, false);
                proto.fd = wireRate > 1000000;
                return {wireRate, probeNode(proto, false)};
            } catch (const CanNoReply &) {
                if (heartbeatNode && heartbeatNode != proto.node && wireRate > 1000000) {
                    throw std::runtime_error(QString("已在 FD 1M/%1M 收到节点 %2 的心跳，但所选节点 %3 未应答。")
                                                 .arg(wireRate / 1000000)
                                                 .arg(heartbeatNode)
                                                 .arg(proto.node)
                                                 .toStdString());
                }
            }
        }
    }
    // Devices with disabled heartbeats and legacy devices are identified by a read-only reply.
    for (int rate : rates) {
        const int controllerRate =
            !legacy && rate == 1000000 ? appListenRate(rate, rates.first(), active > 1000000 ? active : 0) : rate;
        select(controllerRate, false);
        try {
            proto.fd = rate > 1000000;
            return {rate, probeNode(proto, legacy)};
        } catch (const CanNoReply &) {
            // Adapter/USB failures and cancellation propagate instead of starting another attempt.
        }
    }
    throw std::runtime_error(QString("已检测 %1 种 CAN 速率，节点 %2 未应答；请检查节点号、协议和电机供电。")
                                 .arg(rates.size())
                                 .arg(proto.node)
                                 .toStdString());
}
