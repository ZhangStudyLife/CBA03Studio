#include "protocol.h"
#include <iostream>

namespace {
QByteArray record(quint16 offset, int type, const QByteArray &bytes) {
    QByteArray row = char(bytes.size()) + be16(offset) + char(type) + bytes;
    quint8 sum = 0;
    for (auto byte : row)
        sum += quint8(byte);
    return ":" + (row + char(-sum)).toHex() + "\n";
}
} // namespace

int main(int argc, char **argv) {
    try {
        QTemporaryDir dir;
        require(dir.isValid(), "missing temporary directory");
        auto file = [&](QString name, QByteArray data) {
            QFile out(dir.filePath(name));
            require(out.open(QIODevice::WriteOnly) && out.write(data) == data.size(), "cannot write fixture");
            return out.fileName();
        };
        auto invalid = [&](QString path, const QString &digest = {}) {
            try {
                firmwareImage(path, digest);
            } catch (const std::runtime_error &) {
                return;
            }
            throw std::runtime_error(("unexpectedly accepted " + path).toStdString());
        };
        const auto valid = QByteArray::fromHex("002000200980000800bf");
        const auto bin = file("app.bin", valid);
        const auto upper = record(0, 4, be16(0x800)), eof = record(0, 1, {});
        const auto data = record(0x8000, 0, valid);
        const auto hex = upper + data + eof;
        const auto digest = QString::fromLatin1(firmwareSha256(valid));
        require(firmwareImage(bin, digest) == valid, "BIN bytes changed");
        require(firmwareImage(file("app.HEX", hex), digest) == valid, "HEX address or byte order");
        auto partial = record(0x8000, 0, valid.left(4) + QByteArray::fromHex("0d800008"));
        auto sparse = upper + record(0x800c, 0, valid.right(2)) + partial + eof;
        require(firmwareImage(file("sparse.hex", sparse)) == QByteArray::fromHex("002000200d800008ffffffff00bf"),
                "out-of-order sparse HEX");
        invalid(bin, QString(64, '0'));
        invalid(file("swapped.bin", valid + "extra"), digest);
        invalid(file("unknown.txt", valid));
        invalid(file("short.bin", valid.left(7)));
        invalid(file("vector.bin", QByteArray(10, 0)));
        invalid(file("handler.bin", QByteArray::fromHex("002000200180000800bf")));
        invalid(file("hole.bin", valid.left(8) + QByteArray::fromHex("ffff")));
        invalid(file("even.bin", QByteArray::fromHex("002000200880000800bf")));
        invalid(file("large.bin", valid.leftJustified(Cba03::appEnd - Cba03::appBase + 1, 'x')));
        invalid(file("bad.hex", ":" + hex.mid(2)));
        invalid(file("overlap.hex", upper + data + record(0x8009, 0, "x") + eof));
        invalid(file("boot.hex", upper + data + record(0x7fff, 0, "x") + eof));
        invalid(file("settings.hex", upper + data + record(0, 4, be16(0x807)) + record(0xbfff, 0, "xy") + eof));
        invalid(file("eof.hex", upper + data + record(0, 1, "x")));
        invalid(file("trailing.hex", hex + data));
        invalid(file("address.hex", record(3, 4, be16(0x800)) + data + eof));
        invalid(file("missing.hex", upper + data));
        invalid(file("start.hex", upper + data + record(1, 5, "x") + eof));
        invalid(file("empty-entry.hex", upper + partial + record(0x8100, 0, "x") + eof));
        if (argc == 3) {
            auto image = firmwareImage(QString::fromLocal8Bit(argv[1]));
            require(image == firmwareImage(QString::fromLocal8Bit(argv[2])), "binary and HEX differ");
            std::cout << "application bytes=" << image.size() << " sha256=" << firmwareSha256(image).constData()
                      << '\n';
        }
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
