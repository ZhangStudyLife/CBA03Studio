#include "protocol.h"
#include <iostream>

int main() {
    try {
        QTemporaryDir dir;
        require(dir.isValid(), "missing temporary directory");
        auto file = [&](QString name, QByteArray data) {
            QFile out(dir.filePath(name));
            require(out.open(QIODevice::WriteOnly) && out.write(data) == data.size(), "cannot write fixture");
            return out.fileName();
        };
        auto valid = QByteArray::fromHex("0020002001800008");
        require(firmwareImage(file("app.bin", valid)) == valid, "BIN bytes changed");
        QByteArray hex = ":020000040800F2\n:088000000020002001800008AF\n:00000001FF\n";
        require(firmwareImage(file("app.hex", hex)) == valid, "HEX address or byte order");
        for (auto path : {file("checksum.hex", hex.replace("08AF", "08AA")), file("short.bin", valid.left(7)),
                          file("vector.bin", QByteArray(8, 0))}) {
            try {
                firmwareImage(path);
                return 2;
            } catch (const std::runtime_error &) {
            }
        }
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
