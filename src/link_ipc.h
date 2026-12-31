#pragma once
#include <QtCore>
#include <iosfwd>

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
