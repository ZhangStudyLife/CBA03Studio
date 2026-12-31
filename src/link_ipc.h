#pragma once
#include <QtCore>
#include <iosfwd>

// A complete firmware descriptor is at most 64 KiB. Allow room for JSON and configuration backups.
inline constexpr qsizetype maxLinkLineBytes = 256 * 1024;

QByteArray eventLine(const QString &event, QJsonObject payload);
QJsonObject readLinkMessage(std::istream &input);

class LinkProcess : public QProcess {
  public:
    LinkProcess();
    std::function<void(QJsonObject)> onEvent;
    void sendCommand(const QJsonObject &command);

  private:
    QByteArray pending;
    bool discarding = false;
    void readEvents();
};
