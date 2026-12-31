#include "protocol.h"
#include <algorithm>
#include <thread>

using namespace Cba03;

void upgrade(Channel &bus, const QByteArray &image, const std::function<void(QString)> &progress, bool recovery) {
    validateFirmware(image);
    auto send = [&](quint32 id, const QByteArray &data) { bus.send({id, data, false, false}); };
    auto recv = [&](quint32 id, int ms = 2000) {
        // Early bootloaders use ID 0 for SYNC and READ. Other replies must match the command.
        return bus
            .wait(
                [=](const Frame &f) {
                    return !f.ext && !f.fd && (f.id == id || (f.id == 0 && (id == 0x128 || id == 0x11)));
                },
                ms)
            .data;
    };
    auto status = [](const QByteArray &data, char value) {
        return data == QByteArray(1, value) || data == QByteArray(1, value).leftJustified(8, 0);
    };
    auto ack = [&](quint32 id, int ms = 2000) {
        require(status(recv(id, ms), 0x79), QString("引导器未确认命令 0x%1").arg(id, 2, 16, QChar('0')));
    };
    auto identify = [&](int windowMs) {
        using namespace std::chrono;
        const auto deadline = steady_clock::now() + milliseconds(windowMs);
        bus.flush();
        for (;;) {
            const auto now = steady_clock::now();
            require(now < deadline, "引导器握手超时，请确认仅连接目标设备并检查 500 kbit/s 总线");
            const auto next = std::min(now + 120ms, deadline);
            send(0x128, QByteArray(1, 0x7f));
            try {
                const auto sync = recv(0x128, int(ceil<milliseconds>(next - now).count()));
                // A bootloader already in command mode NACKs repeated SYNC. Confirm its ID before proceeding.
                require(status(sync, 0x79) || status(sync, 0x1f), "引导器握手响应无效");
                break;
            } catch (const CanNoReply &) {
                // A powered-off target can produce immediate adapter errors instead of a timeout.
                // Space retries so they still cover the bootloader's 200 ms power-on window.
                std::this_thread::sleep_until(next);
            }
        }
        send(0x02, {});
        ack(0x02);
        require(recv(0x02) == be16(0x0469), "引导器 ID 与 N32H473 OpenBootloader 不符");
        ack(0x02);
    };

    progress(recovery ? "正在等待引导器握手，必要时请在 15 秒内给目标设备重新上电" : "正在确认引导器 ID");
    identify(recovery ? 15000 : 2000);
    for (int i = 0; i < pages(image.size()); ++i) {
        int page = firstPage + i;
        progress(QString("擦除应用页 %1").arg(page));
        send(0x44, be16(1));
        ack(0x44);
        ack(0x44);
        send(0x44, be16(page).leftJustified(8, 0));
        ack(0x44, 30000);
    }
    auto report = [&](const QString &step, int done) {
        if (done % 4096 == 0 || done == image.size())
            progress(QString("%1 %2%").arg(step).arg(100 * done / image.size()));
    };
    for (int offset = 0; offset < image.size(); offset += 256) {
        int size = std::min(256, int(image.size()) - offset);
        send(0x31, be32(appBase + offset) + char(size - 1));
        ack(0x31);
        for (int i = 0; i < size; i += 8)
            send(0x31, image.mid(offset + i, 8).leftJustified(8, char(0xff)));
        ack(0x31);
        report("写入", offset + size);
    }
    // Match robot_mc's 64-byte verify window so adapters need to buffer only eight data frames.
    constexpr int verifyBlock = 64;
    for (int offset = 0; offset < image.size(); offset += verifyBlock) {
        int size = std::min(verifyBlock, int(image.size()) - offset);
        auto verify = [&] {
            send(0x11, be32(appBase + offset) + char(size - 1));
            ack(0x11);
            for (int i = 0; i < size; i += 8) {
                auto frame = recv(0x11);
                const int n = std::min(8, size - i);
                require((frame.size() == n || frame.size() == 8) &&
                            QByteArrayView(frame).first(n) == QByteArrayView(image).sliced(offset + i, n),
                        QString("固件读回校验失败 @ %1").arg(appBase + offset + i, 8, 16, QChar('0')));
            }
            ack(0x11);
        };
        try {
            verify();
        } catch (const CanTimeout &) {
            progress("读回超时，重新确认引导器并重读当前块");
            identify(360);
            verify();
        }
        report("校验", offset + size);
    }
    send(0x21, be32(appBase));
    ack(0x21);
    ack(0x21);
}
