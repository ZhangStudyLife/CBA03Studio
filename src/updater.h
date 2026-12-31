#pragma once
#include <QtNetwork>
#include <functional>
#include <memory>

struct StudioRelease {
    QString version, filename;
    QUrl download;
    QByteArray digest;
    qint64 size = 0;
};

// Returns an empty version for an up-to-date client. Invalid release metadata raises an error.
StudioRelease studioRelease(const QJsonObject &release, const QString &current);

class StudioUpdater : public QObject {
  public:
    explicit StudioUpdater(QObject *parent, QNetworkAccessManager *transport = nullptr);
    void check();
    void cancel();
    bool pending() const { return staged; }
    bool apply();
    std::function<void(QString)> report;

  private:
    QNetworkAccessManager *network;
    QNetworkReply *active = nullptr;
    std::unique_ptr<QTemporaryDir> stage;
    QFile output;
    QCryptographicHash hash{QCryptographicHash::Sha256};
    StudioRelease release;
    bool staged = false;
    int percent = -1;
    QDeadlineTimer retryAfter;
    QString cache;
    void releaseNetwork();
    void download();
    void consume(QNetworkReply *reply);
    void fail(QString reason);
};
