#pragma once
#include <QtCore>

QByteArray eventLine(const QString &event, QJsonObject payload);

class LinkProcess : public QProcess {
  public:
    LinkProcess();
    std::function<void(QJsonObject)> onEvent;
    void sendCommand(const QJsonObject &command);

  private:
    QByteArray pending;
    void readEvents();
};
