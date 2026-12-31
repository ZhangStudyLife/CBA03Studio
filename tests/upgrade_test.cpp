#include "protocol.h"
#include "session.h"
#include "adapter_channel.h"
#include <iostream>

using namespace Cba03;
namespace {
// Model the Classic CAN bootloader, including the initial ID-zero response of older boards.
struct Bootloader final : Channel {
    QList<Frame> replies;
    QList<int> erased;
    QByteArray flash = QByteArray(appEnd - appBase, char(0xff));
    int id = 0x0469, syncs = 0, ignoreSync = 0, next = 0, remaining = 0, reads = 0, go = 0;
    bool nackSync = false, rejectErase = false, corrupt = false, dropRead = false, shortRead = false, paddedAck = false;
    void flush() override { replies.clear(); }
    void speed(int, int) override {}
    Frame wait(const std::function<bool(const Frame &)> &match, int) override {
        if (syncs == 1 && ignoreSync > 0)
            throw CanNoReply("simulated missing CAN ACK during power-up");
        while (!replies.isEmpty()) {
            auto f = replies.takeFirst();
            if (match(f))
                return f;
        }
        throw CanTimeout();
    }
    void send(Frame f) override {
        require(!f.ext && !f.fd && f.data.size() <= 8, "expected Classic standard frame");
        auto respond = [&](QByteArray bytes) { replies.append(Frame{f.id, bytes, false, false}); };
        auto ack = [&] { respond(QByteArray(1, 0x79).leftJustified(paddedAck ? 8 : 1, 0)); };
        if (f.id == 0x128) {
            require(f.data == QByteArray(1, 0x7f), "invalid SYNC");
            if (++syncs > ignoreSync)
                replies.append(Frame{0, QByteArray(1, nackSync ? 0x1f : 0x79), false, false});
        } else if (f.id == 0x02) {
            require(f.data.isEmpty(), "GET ID payload");
            ack();
            respond(be16(id));
            ack();
        } else if (f.id == 0x44) {
            if (f.data.size() == 2) {
                require(f.data == be16(1), "invalid erase command");
                if (rejectErase) {
                    respond(QByteArray(1, 0x1f));
                    return;
                }
                ack();
            } else {
                auto page = qFromBigEndian<quint16>(f.data.constData());
                require(f.data == be16(page).leftJustified(8, 0) && page >= 4 && page < 62, "non-application page");
                erased.append(page);
            }
            ack();
        } else if (f.id == 0x31 && remaining) {
            require(f.data.size() == 8, "short write frame");
            int n = std::min(remaining, 8);
            flash.replace(next, n, f.data.left(n));
            next += n;
            remaining -= n;
            if (!remaining)
                ack();
        } else if (f.id == 0x31 || f.id == 0x11) {
            require(f.data.size() == 5, "write or read command");
            auto address = u32(f.data);
            int count = quint8(f.data[4]) + 1;
            require(address >= appBase && address + count <= appEnd, "access outside application");
            if (f.id == 0x31) {
                require(address == appBase + next, "write sequence");
                remaining = count;
            } else {
                require(count <= 64, "read burst too large");
                if (++reads == 1 && dropRead)
                    return;
                ack();
                for (int i = 0; i < count; i += 8) {
                    auto bytes = flash.mid(address - appBase + i, 8);
                    if (corrupt)
                        bytes[0] ^= 1;
                    respond(shortRead ? bytes.left(1) : bytes);
                }
            }
            ack();
        } else {
            require(f.id == 0x21 && f.data == be32(appBase) && !remaining && reads, "unexpected GO");
            ++go;
            ack();
            ack();
        }
    }
};
void fails(Bootloader &bus, const QByteArray &bytes) {
    try {
        upgrade(bus, bytes, [](QString) {});
    } catch (const std::runtime_error &) {
        require(!bus.go, "started application after failure");
        return;
    }
    throw std::runtime_error("upgrade did not fail");
}

void changedDeviceTest(const QByteArray &image, bool fd) {
    QTemporaryDir dir;
    QFile file(dir.filePath("device-check.bin"));
    require(dir.isValid() && file.open(QIODevice::WriteOnly) && file.write(image) == image.size(), "fixture failed");
    file.close();
    auto adapter = makeAdapter([] { return false; });
    std::atomic_bool ended = false, interrupted = false;
    Session session(*adapter, 1, fd, ended, interrupted, [](QString, QJsonObject) {});
    // The detector saw an older application (Classic), or another serial with the same firmware (FD).
    session.connectMotor(be32(0x040259) + (fd ? be32(0x010007) + be32(1) + be32(2) : be32(0x010006)));
    int queries = 0;
    adapter->observeTx = [&](const Frame &f) {
        const auto type = (f.id >> 18) & 255;
        require(f.ext && type != 0x20 && type != 0x21, "sent a maintenance action before rechecking identity");
        if (type == 0x46)
            ++queries;
    };
    try {
        session.runCommand({{"op", "upgrade"}, {"path", file.fileName()}});
    } catch (const std::runtime_error &error) {
        require(!session.boot && queries == 1 && QString::fromUtf8(error.what()).contains("序列号已变化"),
                QString("unexpected preflight failure: ") + QString::fromUtf8(error.what()));
        return;
    }
    throw std::runtime_error("accepted replacement device");
}
} // namespace

int main(int argc, char **argv) {
    try {
        const auto fixture = QByteArray::fromHex("002000200980000800bf").leftJustified(pageSize + 13, 'x');
        const auto image = argc == 2 ? firmwareImage(QString::fromLocal8Bit(argv[1])) : fixture;
        changedDeviceTest(image, false);
        changedDeviceTest(image, true);
        Bootloader good;
        good.nackSync = good.dropRead = true;
        good.ignoreSync = 2;
        QString last;
        upgrade(good, image, [&](QString s) { last = s; }, true);
        require(good.syncs == 4 && good.go == 1 && last == "校验 100%", "retry / completion");
        require(good.flash.left(image.size()) == image && good.next == image.size(), "flash mismatch");
        require(good.erased.size() == pages(image.size()), "wrong erase extent");
        for (int i = 0; i < good.erased.size(); ++i)
            require(good.erased[i] == firstPage + i, "wrong erase page");
        Bootloader single;
        single.paddedAck = true;
        upgrade(single, fixture.left(385), [](QString) {});
        require(single.go == 1 && single.erased == QList<int>{4} && single.flash.left(385) == fixture.left(385),
                "single page / padded acknowledgement");
        Bootloader unknown;
        unknown.id = 0x0400;
        fails(unknown, image);
        require(unknown.erased.isEmpty() && !unknown.next, "unknown bootloader must not erase");
        Bootloader rejected;
        rejected.rejectErase = true;
        fails(rejected, image);
        require(rejected.erased.isEmpty() && !rejected.next, "NACK must prevent write");
        Bootloader corrupt;
        corrupt.corrupt = true;
        fails(corrupt, image);
        Bootloader truncated;
        truncated.shortRead = true;
        fails(truncated, image);
        Bootloader unresponsive;
        unresponsive.ignoreSync = 200;
        fails(unresponsive, image);
        require(unresponsive.erased.isEmpty(), "erased without SYNC");
        Bootloader invalid;
        fails(invalid, image.leftJustified(appEnd - appBase + 1, 'x'));
        require(!invalid.syncs, "sent frames for invalid image");
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
