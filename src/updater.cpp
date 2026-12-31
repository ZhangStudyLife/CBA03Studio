#include "updater.h"
#include "version.h"
#include <stdexcept>
#include <qt_windows.h>
#include <tlhelp32.h>

namespace {
constexpr qint64 maxManifest = 64 * 1024;
constexpr qint64 chunkSize = 64 * 1024;
bool otherStudioRunning() {
    // The installer's AppMutex spans both editions in this Windows session. A standalone
    // CLI or SDK worker may be controlling a motor even if this window is disconnected.
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return true;
    const auto closeSnapshot = qScopeGuard([&] { CloseHandle(snapshot); });
    const auto current = GetCurrentProcessId();
    DWORD session = 0;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (!ProcessIdToSessionId(current, &session) || !Process32FirstW(snapshot, &entry))
        return true;
    do {
        if (entry.th32ProcessID == current ||
            (_wcsicmp(entry.szExeFile, L"CBA03Studio.exe") && _wcsicmp(entry.szExeFile, L"CBA03Link.exe")))
            continue;
        DWORD other = 0;
        if (ProcessIdToSessionId(entry.th32ProcessID, &other) && other == session)
            return true;
    } while (Process32NextW(snapshot, &entry));
    return false;
}
void requireRelease(bool ok, const QString &message) {
    if (!ok)
        throw std::runtime_error(message.toStdString());
}
QNetworkRequest request(const QUrl &url) {
    QNetworkRequest r(url);
    r.setRawHeader("User-Agent", "CBA03Studio/" STUDIO_VERSION);
    r.setRawHeader("Accept-Encoding", "identity");
    r.setTransferTimeout(30000);
    r.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    return r;
}
} // namespace
StudioRelease studioRelease(const QJsonObject &metadata, const QString &current) {
    const QString tag = metadata.value("tag_name").toString();
    static const QRegularExpression tagPattern(R"(^v(0|[1-9][0-9]{0,4})\.(0|[1-9][0-9]{0,4})\.(0|[1-9][0-9]{0,4})\z)");
    requireRelease(metadata.value("draft") == false && metadata.value("prerelease") == false &&
                       tagPattern.match(tag).hasMatch(),
                   "发布版本号无效");
    StudioRelease result;
    result.version = tag.mid(1);
    const auto version = QVersionNumber::fromString(result.version);
    requireRelease(version.majorVersion() <= 65535 && version.minorVersion() <= 65535 &&
                       version.microVersion() <= 65535,
                   "发布版本超出 Windows 版本号范围");
    if (version <= QVersionNumber::fromString(current))
        return {};
    result.filename = STUDIO_RELEASE_NAME "-" + tag + "-windows-x64.exe";
    result.download = QUrl("https://github.com/" STUDIO_REPOSITORY "/releases/download/" + tag + "/" + result.filename);
    for (auto value : metadata.value("assets").toArray()) {
        auto asset = value.toObject();
        if (asset.value("name").toString() != result.filename)
            continue;
        requireRelease(result.digest.isEmpty(), "更新清单含重名安装包");
        QString digest = asset.value("digest").toString();
        result.size = asset.value("size").toInteger();
        requireRelease(asset.value("browser_download_url").toString() == result.download.toString() &&
                           asset.value("state") == "uploaded" && result.size > 0 &&
                           result.size <= 512LL * 1024 * 1024 &&
                           QRegularExpression(R"(^sha256:[0-9a-fA-F]{64}\z)").match(digest).hasMatch(),
                       "安装包地址、大小或 SHA-256 无效");
        result.digest = QByteArray::fromHex(digest.mid(7).toLatin1());
    }
    requireRelease(!result.digest.isEmpty(), "此版本缺少 Windows x64 安装包");
    return result;
}
StudioUpdater::StudioUpdater(QObject *parent, QNetworkAccessManager *transport) : QObject(parent), network(transport) {
    cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/updates";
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
void StudioUpdater::releaseNetwork() {
    if (network && network->parent() == this)
        std::exchange(network, nullptr)->deleteLater();
}
void StudioUpdater::cancel() {
    if (auto *reply = std::exchange(active, nullptr)) {
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    releaseNetwork();
    output.close();
    stage.reset();
    staged = false;
    retryAfter = QDeadlineTimer{};
}
void StudioUpdater::fail(QString reason) {
    cancel();
    report("更新失败 · " + reason);
}
void StudioUpdater::check() {
    if (active || staged)
        return;
    if (!network)
        network = new QNetworkAccessManager(this);
    report("正在检查 GitHub 发布…");
    auto r = request(
        QUrl("https://github.com/" STUDIO_REPOSITORY "/releases/latest/download/" STUDIO_RELEASE_NAME "-update.json"));
    auto *reply = active = network->get(r);
    reply->setReadBufferSize(maxManifest + 1);
    connect(reply, &QNetworkReply::readyRead, this, [this, reply] {
        if (reply->bytesAvailable() > maxManifest)
            fail("更新清单过大");
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        active = nullptr;
        if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 404) {
            releaseNetwork();
            report("尚无可用的公开发行版");
            return;
        }
        if (reply->error() != QNetworkReply::NoError) {
            fail(reply->errorString());
            return;
        }
        try {
            const auto bytes = reply->read(maxManifest + 1);
            requireRelease(bytes.size() <= maxManifest, "更新清单过大");
            release = studioRelease(QJsonDocument::fromJson(bytes).object(), STUDIO_VERSION);
        } catch (const std::exception &e) {
            fail(QString::fromUtf8(e.what()));
            return;
        }
        if (release.version.isEmpty()) {
            releaseNetwork();
            report("已是最新版本 · v" STUDIO_VERSION);
            return;
        }
        download();
    });
}
void StudioUpdater::consume(QNetworkReply *reply) {
    char bytes[chunkSize];
    while (reply->bytesAvailable() > 0) {
        const auto n = reply->read(bytes, sizeof(bytes));
        if (n <= 0 || output.pos() + n > release.size || output.write(bytes, n) != n) {
            fail("安装包超出声明大小或读写失败");
            return;
        }
        hash.addData(QByteArrayView(bytes, n));
    }
}
void StudioUpdater::download() {
    if (!QDir().mkpath(cache)) {
        fail("无法创建更新缓存目录");
        return;
    }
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
    percent = -1;
    auto *reply = active = network->get(request(release.download));
    reply->setReadBufferSize(2 * chunkSize);
    report("正在下载 v" + release.version + "…");
    connect(reply, &QNetworkReply::readyRead, this, [this, reply] { consume(reply); });
    connect(reply, &QNetworkReply::downloadProgress, this, [this](qint64 n, qint64) {
        if (n >= 0 && n <= release.size && 100 * n / release.size != percent) {
            percent = int(100 * n / release.size);
            report(QString("正在下载 v%1 · %2%").arg(release.version).arg(percent));
        }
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
        releaseNetwork();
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
    if (!staged || !retryAfter.hasExpired())
        return false;
    if (otherStudioRunning()) {
        retryAfter.setRemainingTime(3000);
        report("已校验，正在等待其他工作台、命令行和通信进程退出");
        return false;
    }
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
