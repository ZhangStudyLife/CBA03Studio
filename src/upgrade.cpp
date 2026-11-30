#include "protocol.h"
#include <algorithm>
namespace {
constexpr quint32 base = 0x08008000, end = 0x0807c000, pageSize = 0x2000;
}
QByteArray firmwareImage(const QString &path) {
    QFile f(path);
    require(f.open(QIODevice::ReadOnly), f.errorString());
    require(f.size() > 0 && f.size() < 4 * 1024 * 1024, "固件文件大小无效");
    QByteArray image = f.readAll();
    if (path.endsWith(".hex", Qt::CaseInsensitive)) {
        auto lines = image.split('\n');
        image.clear();
        quint32 upper = 0;
        bool eof = false;
        for (auto line : lines) {
            line = line.trimmed();
            if (line.isEmpty())
                continue;
            require(!eof && line.startsWith(':') && line.size() % 2 == 1, "HEX 文件格式错误");
            QByteArray row = QByteArray::fromHex(line.mid(1));
            require(row.size() >= 5 && row.toHex() == line.mid(1).toLower() &&
                        row.size() == 5 + quint8(row[0]),
                    "HEX 记录长度错误");
            quint8 sum = 0;
            for (char c : row)
                sum += quint8(c);
            require(sum == 0, "HEX 校验失败");
            int len = quint8(row[0]), type = quint8(row[3]);
            quint32 off = qFromBigEndian<quint16>(row.data() + 1);
            if (type == 0 && len) {
                quint64 addr = quint64(upper) + off;
                require(addr >= base && addr + len <= end, "HEX 数据超出应用区");
                int i = int(addr - base);
                if (image.size() < i + len)
                    image.append(QByteArray(i + len - image.size(), char(0xff)));
                std::copy_n(row.constData() + 4, len, image.data() + i);
            } else if (type == 2 || type == 4) {
                require(len == 2, "HEX 地址长度错误");
                upper = quint32(qFromBigEndian<quint16>(row.data() + 4)) << (type == 4 ? 16 : 4);
            } else if (type == 1)
                eof = true;
            else
                require(type == 0 || type == 3 || type == 5, "未知 HEX 记录类型");
        }
        require(eof, "HEX 文件缺少结束记录");
    }
    require(image.size() >= 8 && image.size() <= end - base, "固件长度超出应用区");
    auto sp = qFromLittleEndian<quint32>(image.constData()),
         pc = qFromLittleEndian<quint32>(image.constData() + 4);
    require(sp > 0x20000000 && sp <= 0x20024000 && (sp & 3) == 0 && (pc & 1) && pc >= base &&
                pc < base + image.size(),
            "向量表与 CBA03 应用区不符");
    return image;
}
void upgrade(Channel &bus, const QByteArray &image, const std::function<void(QString)> &progress) {
    auto send = [&](int id, QByteArray d) { bus.send({quint32(id), d, false, false}); };
    auto recv = [&](int id, int ms = 2000) {
        return bus.wait([=](const Frame &f) { return !f.ext && (f.id == quint32(id) || f.id == 0); }, ms)
            .data;
    };
    auto ack = [&](int id, int ms = 2000) {
        require(recv(id, ms).startsWith(char(0x79)), "引导器没有确认当前步骤");
    };
    bus.flush();
    send(0x128, QByteArray(1, 0x7f));
    ack(0x128);
    for (int offset = 0; offset < image.size(); offset += pageSize) {
        int page = 4 + offset / pageSize;
        progress(QString("擦除应用页 %1").arg(page));
        send(0x44, be16(1));
        ack(0x44);
        ack(0x44);
        send(0x44, be16(page).leftJustified(8, 0));
        ack(0x44, 30000);
    }
    for (bool verify : {false, true}) {
        int cmd = verify ? 0x11 : 0x31;
        for (int offset = 0; offset < image.size(); offset += 256) {
            auto part = image.mid(offset, 256);
            send(cmd, be32(base + offset) + char(part.size() - 1));
            ack(cmd);
            if (verify) {
                QByteArray got;
                while (got.size() < part.size()) {
                    auto chunk = recv(cmd);
                    require(!chunk.isEmpty(), "读回空帧");
                    got += chunk;
                }
                require(got.left(part.size()) == part,
                        QString("固件读回校验失败 @ %1").arg(base + offset, 8, 16, QChar('0')));
            } else {
                for (int i = 0; i < part.size(); i += 8)
                    send(cmd, part.mid(i, 8).leftJustified(8, char(0xff)));
            }
            ack(cmd);
            if (offset % 4096 == 0)
                progress(QString("%1 %2%").arg(verify ? "校验" : "写入").arg(100 * offset / image.size()));
        }
    }
    send(0x21, be32(base));
    ack(0x21);
    ack(0x21);
}
