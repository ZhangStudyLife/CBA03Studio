#include "updater.h"
#include "version.h"
#include "protocol.h"
#include <iostream>

class LocalReleases final : public QNetworkAccessManager {
  public:
    QTcpServer server;
    QList<QUrl> requested;
    QByteArray installer = "test installer", served = installer;
    QString filename = STUDIO_RELEASE_NAME "-v99.0.0-windows-x64.exe";
    QUrl asset{"https://github.com/" STUDIO_REPOSITORY "/releases/download/v99.0.0/" + filename};
    LocalReleases() {
        require(server.listen(QHostAddress::LocalHost), "fixture server failed to listen");
        setProxy(QNetworkProxy::NoProxy);
        connect(&server, &QTcpServer::newConnection, this, [this] {
            auto socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
                auto available = socket->peek(socket->bytesAvailable());
                if (!available.contains("\r\n\r\n"))
                    return;
                auto request = socket->readAll();
                auto digest = QCryptographicHash::hash(installer, QCryptographicHash::Sha256).toHex();
                QJsonObject file{{"name", filename},
                                 {"size", installer.size()},
                                 {"state", "uploaded"},
                                 {"digest", "sha256:" + QString::fromLatin1(digest)},
                                 {"browser_download_url", asset.toString()}};
                QJsonObject metadata{{"tag_name", "v99.0.0"}, {"assets", QJsonArray{file}}};
                QByteArray body = request.startsWith("GET /manifest ") ? QJsonDocument(metadata).toJson() : served;
                socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " +
                              QByteArray::number(body.size()) + "\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });
    }
    QNetworkReply *createRequest(Operation op, const QNetworkRequest &req, QIODevice *data) override {
        requested << req.url();
        auto redirected = req;
        const QString path = req.url() == asset ? "/installer" : "/manifest";
        redirected.setUrl(QUrl(QString("http://127.0.0.1:%1").arg(server.serverPort()) + path));
        return QNetworkAccessManager::createRequest(op, redirected, data);
    }
};

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QStandardPaths::setTestModeEnabled(true);
    app.setOrganizationName("CBA03StudioTests");
    app.setApplicationName("UpdaterTest-" + QUuid::createUuid().toString(QUuid::WithoutBraces));
    try {
        LocalReleases releases;
        StudioUpdater updater(nullptr, &releases);
        QString message;
        updater.report = [&](QString s) { message = s; };
        const QUrl manifest("https://github.com/" STUDIO_REPOSITORY "/releases/latest/download/" STUDIO_RELEASE_NAME
                            "-update.json");
        for (auto payload : {releases.installer, QByteArray("bad installer!"), releases.installer + "trailing",
                             releases.installer.left(3)}) {
            releases.served = payload;
            releases.requested.clear();
            updater.check();
            updater.check();
            QElapsedTimer timeout;
            timeout.start();
            while (!updater.pending() && !message.startsWith("更新失败") && timeout.elapsed() < 4000)
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            require(releases.requested == QList<QUrl>{manifest, releases.asset},
                    "unexpected release URL or duplicate request");
            require(updater.pending() == (payload == releases.installer), "incorrect staged state: " + message);
            require(updater.pending() || message.startsWith("更新失败"), "verification timed out");
            updater.cancel();
            require(!updater.pending(), "cancel did not discard stage");
        }
        updater.check();
        updater.cancel();
        QCoreApplication::processEvents();
        require(!updater.pending(), "cancelled transfer staged a release");
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
