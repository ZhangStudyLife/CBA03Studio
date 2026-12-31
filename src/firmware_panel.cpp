#include "firmware_panel.h"
#include "firmware.h"
#include <QtWidgets>

namespace {
constexpr auto repository = "https://github.com/cyberbeast0829/robot_mc";
}

FirmwarePanel::FirmwarePanel(QWidget *parent) : QGroupBox("CBA03 开源固件 · HW 4.2.89", parent) {
    auto layout = new QVBoxLayout(this);
    auto actions = new QHBoxLayout;
    layout->addLayout(actions);
    check = new QPushButton("检查官方源码");
    compile = new QPushButton("编译 BIN…");
    compile->setToolTip("需要 PATH 中的 Arm GNU Toolchain。仅编译到本机，写入设备需要单独确认。");
    auto browse = new QPushButton("查看源码");
    for (auto b : {check, compile, browse})
        actions->addWidget(b);
    actions->addStretch();
    watch = new QCheckBox("启动时检查源码更新");
    watch->setChecked(QSettings().value("firmware/checkAtStartup", false).toBool());
    watch->setToolTip("只检查 CBA03 分支提交和版本，不会自动编译或写入设备。");
    connect(watch, &QCheckBox::toggled, this,
            [](bool checked) { QSettings().setValue("firmware/checkAtStartup", checked); });
    actions->addWidget(watch);
    summary = new QLabel;
    summary->setWordWrap(true);
    summary->setTextFormat(Qt::PlainText);
    summary->setTextInteractionFlags(Qt::TextSelectableByMouse);
    summary->setObjectName("muted");
    layout->addWidget(summary);
    connect(check, &QPushButton::clicked, this, [this] { run(); });
    connect(browse, &QPushButton::clicked, this, [this] {
        QString path = source.isEmpty() ? "/tree/CBA03_v4.2.89" : "/commit/" + source["commit"].toString();
        QDesktopServices::openUrl(QUrl(repository + path));
    });
    connect(compile, &QPushButton::clicked, this, [this] {
        auto name = QString("CBA03-HW4.2.89-FW%1-%2.bin")
                        .arg(source["version"].toString(), source["commit"].toString().left(8));
        auto target = QFileDialog::getSaveFileName(this, "保存本地构建的应用固件", name, "应用固件 (*.bin)");
        if (target.isEmpty())
            return;
        if (QFileInfo::exists(target)) {
            summary->setText("请选择尚不存在的 BIN 文件，已有固件会保留。");
            return;
        }
        run(target);
    });
    limit.setSingleShot(true);
    connect(&limit, &QTimer::timeout, &job, &QProcess::kill);
    connect(&job, &QProcess::errorOccurred, this, [this](auto error) {
        if (error == QProcess::FailedToStart)
            finish(-1);
    });
    connect(&job, &QProcess::finished, this,
            [this](int code, QProcess::ExitStatus status) { finish(status == QProcess::NormalExit ? code : -1); });
    refresh();
}

FirmwarePanel::~FirmwarePanel() {
    // QProcess may emit finished during teardown, after the result fields have been destroyed.
    job.disconnect(this);
    if (active()) {
        job.kill();
        job.waitForFinished(1000);
    }
}

void FirmwarePanel::checkAtStartup() {
    if (watch->isChecked() && !active() && isEnabled() && source.isEmpty())
        run();
}

void FirmwarePanel::setDevice(const QString &hardware, const QString &version) {
    deviceHardware = hardware;
    deviceVersion = version;
    if (!active())
        refresh();
}

QString FirmwarePanel::suggestedPath() const {
    return !active() && !source.isEmpty() && source["commit"] == lastBuild["commit"] ? lastBuild["path"].toString()
                                                                                     : QString();
}

QString FirmwarePanel::expectedDigest(const QString &path) const {
    return !lastBuild.isEmpty() && QFileInfo(path) == QFileInfo(lastBuild["path"].toString())
               ? lastBuild["sha256"].toString()
               : QString();
}

QString FirmwarePanel::buildDescription(const QString &path) const {
    if (expectedDigest(path).isEmpty())
        return {};
    return QString("本地构建 FW %1 · %2").arg(lastBuild["version"].toString(), lastBuild["commit"].toString().left(8));
}

void FirmwarePanel::refresh() {
    const bool compatible = deviceHardware.isEmpty() || deviceHardware == Cba03::hardware;
    check->setEnabled(!active());
    compile->setEnabled(!active() && compatible && !source.isEmpty() && !source["unreleased"].toBool());
    if (source.isEmpty()) {
        summary->setText("从守护兽 robot_mc 查询版本和提交。本地编译需要 Arm GNU Toolchain，不会自动刷写。");
        return;
    }
    const auto latest = source["version"].toString();
    const auto sha = source["commit"].toString().left(8);
    auto text = QString("上游 FW %1 · %2").arg(latest, sha);
    if (revisionChanged)
        text += " · 上游提交已变化";
    if (!compatible)
        text += " · 硬件不匹配";
    else if (source["unreleased"].toBool())
        text += " · 开发版，仅供查看";
    else if (!deviceVersion.isEmpty()) {
        auto diff =
            QVersionNumber::compare(QVersionNumber::fromString(latest), QVersionNumber::fromString(deviceVersion));
        text += " · 当前 FW " + deviceVersion;
        text += diff > 0 ? "，上游版本较新" : diff < 0 ? "，当前版本较新" : "，版本号相同";
    }
    const auto path = suggestedPath();
    if (!path.isEmpty())
        text += "\n已生成 " + QFileInfo(path).fileName() + "，可通过“应用固件升级”选择。";
    summary->setText(text);
}

void FirmwarePanel::run(const QString &target) {
    if (active())
        return;
    output = target;
    QStringList args{"firmware"};
    if (target.isEmpty())
        source = {};
    else
        args << "--build" << source["commit"].toString() << "--output" << target;
    check->setEnabled(false);
    compile->setEnabled(false);
    summary->setToolTip({});
    summary->setText(target.isEmpty() ? "正在检查官方 CBA03 分支…" : "正在核对源码并编译 BIN，请稍候…");
    limit.start(target.isEmpty() ? 65000 : 300000);
    job.start(QCoreApplication::applicationDirPath() + "/CBA03Studio.exe", args);
}

void FirmwarePanel::finish(int exitCode) {
    bool timedOut = !limit.isActive();
    limit.stop();
    auto result = QJsonDocument::fromJson(job.readAllStandardOutput()).object();
    auto error = QString::fromUtf8(job.readAllStandardError()).trimmed().left(400);
    if (exitCode || result["hardware"] != Cba03::hardware ||
        !QRegularExpression("^[0-9a-f]{40}$").match(result["commit"].toString()).hasMatch() ||
        result["version"].toString().isEmpty() || !result["unreleased"].isBool() ||
        (!output.isEmpty() && (source["commit"] != result["commit"] || result["sha256"].toString().size() != 64 ||
                               QFileInfo(output) != QFileInfo(result["path"].toString())))) {
        refresh();
        if (timedOut)
            error = "操作超时，请检查网络或编译工具链";
        summary->setText("固件操作失败 · " + (error.isEmpty() ? QString("请检查 Studio 运行环境") : error));
        return;
    }
    acceptSource(result);
}

void FirmwarePanel::acceptSource(const QJsonObject &result) {
    source = result;
    if (!output.isEmpty()) {
        lastBuild = result;
        summary->setToolTip(output + "\nSHA-256  " + result["sha256"].toString());
    } else {
        const auto commit = result.value("commit").toString();
        QSettings settings;
        const auto previous = settings.value("firmware/lastCommit").toString();
        revisionChanged = !previous.isEmpty() && previous != commit;
        settings.setValue("firmware/lastCommit", commit);
        summary->setToolTip(commit);
        if (revisionChanged && notify)
            notify("守护兽 CBA03 源码有新提交 " + commit.left(8) + "，可在设备维护页查看。");
    }
    refresh();
}
