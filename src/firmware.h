#pragma once
#include <QByteArray>
#include <QString>

namespace Cba03 {
constexpr auto hardware = "4.2.89";
constexpr quint32 appBase = 0x08008000, appEnd = 0x0807c000, pageSize = 0x2000;
constexpr int firstPage = 4;
constexpr int pages(qsizetype size) { return int((size + pageSize - 1) / pageSize); }
} // namespace Cba03

// Hash the application bytes sent over CAN, including 0xff padding of gaps in Intel HEX.
QByteArray firmwareImage(const QString &path, const QString &expectedSha256 = {});
QByteArray firmwareSha256(QByteArrayView image);
void validateFirmware(QByteArrayView image);
