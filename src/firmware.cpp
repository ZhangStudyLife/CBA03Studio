#include "firmware.h"
#include "protocol.h"

using namespace Cba03;
namespace {
constexpr qint64 maxFile = 4 * 1024 * 1024;

QByteArray readHex(QFile &file) {
    QByteArray image;
    QBitArray present(appEnd - appBase);
    quint32 upper = 0;
    bool eof = false;
    // The longest Intel HEX record carries 255 bytes, 5 framing bytes and a colon.
    while (!file.atEnd()) {
        auto line = file.readLine(525);
        require(!line.isEmpty() && file.pos() <= maxFile, "无法完整读取 HEX 文件");
        line = line.trimmed();
        if (line.isEmpty())
            continue;
        require(!eof && line.startsWith(':') && line.size() <= 521 && line.size() % 2 == 1, "HEX 文件格式错误");
        auto row = QByteArray::fromHex(line.mid(1));
        require(row.size() >= 5 && row.toHex() == line.mid(1).toLower() && row.size() == 5 + quint8(row[0]),
                "HEX 记录长度错误");
        quint8 sum = 0;
        for (char c : row)
            sum += quint8(c);
        require(sum == 0, "HEX 校验失败");
        int len = quint8(row[0]), type = quint8(row[3]);
        quint32 off = qFromBigEndian<quint16>(row.constData() + 1);
        auto data = row.constData() + 4;
        if (type == 0) {
            if (!len)
                continue;
            quint64 addr = quint64(upper) + off;
            require(addr >= appBase && addr + len <= appEnd, "HEX 数据超出应用区");
            int start = int(addr - appBase);
            if (image.size() < start + len)
                image.append(QByteArray(start + len - image.size(), char(0xff)));
            for (int i = 0; i < len; i++) {
                require(!present.testBit(start + i) || image.at(start + i) == data[i], "HEX 记录重叠且内容不一致");
                image[start + i] = data[i];
                present.setBit(start + i);
            }
        } else if (type == 1) {
            require(!len && !off, "HEX 结束记录无效");
            eof = true;
        } else if (type == 2 || type == 4) {
            require(len == 2 && !off, "HEX 地址记录无效");
            upper = quint32(qFromBigEndian<quint16>(data)) << (type == 4 ? 16 : 4);
        } else {
            require((type == 3 || type == 5) && len == 4 && !off, "HEX 记录类型或长度无效");
        }
    }
    require(eof, "HEX 文件缺少结束记录");
    for (int i = 0; i < 8; ++i)
        require(present.testBit(i), "HEX 向量表不完整");
    return image;
}
} // namespace

void validateFirmware(QByteArrayView image) {
    require(image.size() >= 10 && image.size() <= appEnd - appBase, "固件长度超出应用区");
    auto sp = qFromLittleEndian<quint32>(image.data());
    auto pc = qFromLittleEndian<quint32>(image.data() + 4);
    require(sp > 0x20000000 && sp <= 0x20024000 && (sp & 3) == 0 && (pc & 1) && pc >= appBase + 8 &&
                pc < appBase + image.size(),
            "向量表与 CBA03 应用区不符");
    auto reset = image.data() + (pc - 1 - appBase);
    require(qFromLittleEndian<quint16>(reset) != 0xffff, "固件复位入口为空");
}

QByteArray firmwareSha256(QByteArrayView image) {
    return QCryptographicHash::hash(image, QCryptographicHash::Sha256).toHex();
}

QByteArray firmwareImage(const QString &path, const QString &expectedSha256) {
    QFile f(path);
    require(f.open(QIODevice::ReadOnly), f.errorString());
    require(f.size() > 0 && f.size() <= maxFile, "固件文件大小无效");
    QByteArray image;
    if (path.endsWith(".hex", Qt::CaseInsensitive))
        image = readHex(f);
    else {
        require(path.endsWith(".bin", Qt::CaseInsensitive), "仅支持 BIN 或 Intel HEX 应用固件");
        auto size = f.size();
        require(size <= appEnd - appBase, "固件长度超出应用区");
        image = f.read(size);
        require(image.size() == size && f.atEnd(), "无法完整读取固件");
    }
    require(f.error() == QFileDevice::NoError, f.errorString());
    validateFirmware(image);
    if (!expectedSha256.isEmpty())
        require(QString::fromLatin1(firmwareSha256(image)) == expectedSha256.toLower(),
                "固件 SHA-256 不匹配，请重新选择文件");
    return image;
}
