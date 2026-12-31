#pragma once
#include "firmware.h"
#include <QtCore>
#include <bit>
#include <chrono>
#include <cmath>
#include <functional>
#include <limits>
#include <stdexcept>
struct Frame {
    quint32 id = 0;
    QByteArray data;
    bool ext = true;
    bool fd = false;
    std::chrono::steady_clock::time_point receivedAt{};
};
inline void require(bool ok, const QString &why) {
    if (!ok)
        throw std::runtime_error(why.toUtf8().constData());
}
inline void require(bool ok, const char *why) {
    if (!ok)
        throw std::runtime_error(why);
}
inline QByteArray be32(quint32 n) {
    QByteArray b(4, 0);
    qToBigEndian(n, b.data());
    return b;
}
inline QByteArray be16(quint16 n) {
    QByteArray b(2, 0);
    qToBigEndian(n, b.data());
    return b;
}
inline quint32 u32(QByteArrayView b) { return qFromBigEndian<quint32>(b.data()); }
inline float real32(QByteArrayView b) { return std::bit_cast<float>(u32(b)); }
inline quint32 floatBits(double n) {
    require(std::abs(n) <= std::numeric_limits<float>::max(), "数值超出 float 范围");
    return std::bit_cast<quint32>(float(n));
}
inline QByteArray floating(double n) { return be32(floatBits(n)); }
struct CanNoReply : std::runtime_error {
    using std::runtime_error::runtime_error;
};
struct CanTimeout : CanNoReply {
    CanTimeout() : CanNoReply("等待 CAN 回包超时") {}
};
struct Channel {
    virtual ~Channel() = default;
    virtual void send(Frame f) = 0;
    virtual Frame wait(const std::function<bool(const Frame &)> &match, int ms) = 0;
    virtual void flush() = 0;
    virtual void speed(int nominal, int data) = 0;
};
struct Protocol {
    Channel &bus;
    int node, seq = 0;
    bool fd;
    quint32 firmware = 0;
    QMap<QString, QJsonObject> endpoints;
    double gear = 0;
    QMap<QString, double> limits;
    void send(int pri, int type, QByteArray data = {}, int sequence = 0, int dest = -1);
    bool isReply(const Frame &f, int type, int sequence) const;
    Frame receive(int type, int sequence = -1, int timeout = 700);
    Frame query(int type, QByteArray payload = {});
    void describe();
    QString read(const QString &name);
    QString write(const QString &name, const QString &value);
    void action(const QString &name);
    void loadLimits();
    double mitPositionRange(const QJsonObject &values) const;
    QByteArray control(int mode, const QJsonObject &values);
    QJsonObject ep(const QString &name) const;
};
quint16 descriptorCrc(QByteArrayView b);
int checkedNodeId(const QString &value);
bool mayRestartDevice(const QString &action);
int endpointWidth(const QString &type);
QByteArray encodeValue(QString type, QString value);
QByteArray encodeEndpointWrite(const QString &name, const QJsonObject &endpoint, const QString &value);
QString decodeValue(QString type, QByteArrayView value);
void upgrade(Channel &bus, const QByteArray &image, const std::function<void(QString)> &progress,
             bool recovery = false);
