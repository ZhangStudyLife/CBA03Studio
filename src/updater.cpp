#include "updater.h"
#include "version.h"
#include <stdexcept>

namespace {
void requireRelease(bool ok, const QString &message) {
    if (!ok)
        throw std::runtime_error(message.toStdString());
}
QNetworkRequest request(const QUrl &url) {
    QNetworkRequest r(url);
    r.setRawHeader("User-Agent", "CBA03Studio/" STUDIO_VERSION);
    r.setTransferTimeout(30000);
    r.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    return r;
}
} // namespace
StudioRelease studioRelease(const QJsonObject &metadata, const QString &current) {
    const QString tag = metadata.value("tag_name").toString();
    static const QRegularExpression tagPattern(R"(^v(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$)");
    requireRelease(!metadata.value("draft").toBool() && !metadata.value("prerelease").toBool() &&
                       tagPattern.match(tag).hasMatch(),
                   "发布版本号无效");
    StudioRelease result;
    result.version = tag.mid(1);
    if (QVersionNumber::fromString(result.version) <= QVersionNumber::fromString(current))
        return {};
    result.filename = STUDIO_RELEASE_NAME "-" + tag + "-windows-x64.exe";
    result.download = QUrl("https://github.com/" STUDIO_REPOSITORY "/releases/download/" + tag + "/" + result.filename);
    for (auto value : metadata.value("assets").toArray()) {
        auto asset = value.toObject();
        if (asset.value("name").toString() != result.filename)
            continue;
        QString digest = asset.value("digest").toString();
        result.size = asset.value("size").toInteger();
        requireRelease(asset.value("browser_download_url").toString() == result.download.toString() &&
                           asset.value("state") == "uploaded" && result.size > 0 &&
                           result.size <= 512LL * 1024 * 1024 &&
                           QRegularExpression("^sha256:[0-9a-fA-F]{64}$").match(digest).hasMatch(),
                       "安装包地址、大小或 SHA-256 无效");
        result.digest = QByteArray::fromHex(digest.mid(7).toLatin1());
        return result;
    }
    throw std::runtime_error("此版本缺少 Windows x64 安装包");
}
StudioUpdater::StudioUpdater(QObject *parent, QNetworkAccessManager *transport)
    : QObject(parent), network(transport ? transport : new QNetworkAccessManager(this)) {
    cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/updates";
    QDir().mkpath(cache);
    // Remove only our known staging files from old interrupted updates.
    for (const auto &entry :
         QDir(cache).entryInfoList({"stage-*"}, QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks)) {
        if (entry.lastModified().daysTo(QDateTime::currentDateTime()) < 2)
            continue;
        QDir folder(entry.absoluteFilePath());
        for (const auto &name :
             folder.entryList({"CBA03Apply.exe", STUDIO_RELEASE_NAME "-v*-windows-x64.exe"}, QDir::Files))
            QFile::remove(folder.filePath(name));
        QDir().rmdir(entry.absoluteFilePath());
    }
}
void StudioUpdater::cancel() {
    if (auto *reply = std::exchange(active, nullptr)) {
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    output.close();
    stage.reset();
    staged = false;
}
void StudioUpdater::fail(QString reason) {
    cancel();
    report("更新失败 · " + reason);
}
void StudioUpdater::check() {
    if (active || staged)
        return;
    report("正在检查 GitHub 发布…");
    auto r = request(
        QUrl("https://github.com/" STUDIO_REPOSITORY "/releases/latest/download/" STUDIO_RELEASE_NAME "-update.json"));
    auto *reply = active = network->get(r);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        active = nullptr;
        if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 404) {
            report("尚无可用的公开发行版");
            return;
        }
        if (reply->error() != QNetworkReply::NoError) {
            fail(reply->errorString());
            return;
        }
        try {
            release = studioRelease(QJsonDocument::fromJson(reply->readAll()).object(), STUDIO_VERSION);
        } catch (const std::exception &e) {
            fail(QString::fromUtf8(e.what()));
            return;
        }
        if (release.version.isEmpty()) {
            report("已是最新版本 · v" STUDIO_VERSION);
            return;
        }
        download();
    });
}
void StudioUpdater::consume(QNetworkReply *reply) {
    auto bytes = reply->readAll();
    if (output.size() + bytes.size() > release.size || output.write(bytes) != bytes.size()) {
        fail("安装包超出声明大小或磁盘写入失败");
        return;
    }
    hash.addData(bytes);
}
void StudioUpdater::download() {
    stage = std::make_unique<QTemporaryDir>(cache + "/stage-XXXXXX");
    if (!stage->isValid()) {
        fail("无法创建更新目录");
        return;
    }
    output.setFileName(stage->filePath(release.filename));
    if (!output.open(QIODevice::WriteOnly)) {
        fail(output.errorString());
        return;
    }
    hash.reset();
    auto *reply = active = network->get(request(release.download));
    report("正在下载 v" + release.version + "…");
    connect(reply, &QNetworkReply::readyRead, this, [this, reply] { consume(reply); });
    connect(reply, &QNetworkReply::downloadProgress, this, [this](qint64 n, qint64 total) {
        if (total > 0)
            report(QString("正在下载 v%1 · %2%").arg(release.version).arg(100 * n / total));
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        if (reply->error() != QNetworkReply::NoError) {
            fail(reply->errorString());
            return;
        }
        consume(reply);
        if (active != reply)
            return;
        active = nullptr;
        reply->deleteLater();
        bool valid = output.flush() && output.size() == release.size && hash.result() == release.digest;
        output.close();
        if (!valid) {
            fail("安装包 SHA-256 或长度校验失败");
            return;
        }
        staged = true;
        report("v" + release.version + " 已校验，工作台空闲后将自动重启更新");
    });
}
bool StudioUpdater::apply() {
    if (!staged)
        return false;
    QString dir = QCoreApplication::applicationDirPath();
    QString helper = stage->filePath("CBA03Apply.exe");
    if (!QFile::copy(dir + "/CBA03Apply.exe", helper)) {
        fail("无法准备更新程序");
        return false;
    }
    if (!QProcess::startDetached(helper,
                                 {QString::number(QCoreApplication::applicationPid()),
                                  QCoreApplication::applicationFilePath(), output.fileName(),
                                  QString::fromLatin1(release.digest.toHex())},
                                 stage->path())) {
        fail("无法启动更新程序");
        return false;
    }
    stage->setAutoRemove(false);
    staged = false;
    return true;
}
