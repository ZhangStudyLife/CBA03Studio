#include "window.h"
#include "firmware.h"
#include "version.h"
#include "telemetry.h"
#include <algorithm>
#include <cmath>
#include <numbers>
namespace {
constexpr int feedbackTimeoutMs = 700;
QString faultText(int f) {
    if (f < 0)
        return "故障状态未知";
    if (f == 0)
        return "无故障";
    QStringList list;
    static const QStringList labels = {"过压",     "过流",     "急停", "位置误差",  "欠压",
                                       "驱动过温", "电机过温", "堵转", "绕组热过载"};
    for (int i = 0; i < labels.size(); i++)
        if (f & (1 << i))
            list << labels[i];
    return QString("0x%1 %2").arg(f, 0, 16).arg(list.join(" / "));
}
QString axisName(int a) {
    switch (a) {
    case 1:
        return "空闲";
    case 4:
        return "校准";
    case 8:
        return "闭环";
    case -1:
        return "等待心跳";
    default:
        return QString("状态 %1").arg(a);
    }
}
} // namespace

QVariant EndpointModel::headerData(int section, Qt::Orientation orientation, int role) const {
    static const QStringList titles = {"设备端点", "类型", "权限", "单位", "范围", "实机读值"};
    if (orientation == Qt::Horizontal && role == Qt::DisplayRole)
        return titles.value(section);
    return {};
}
QVariant EndpointModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || (role != Qt::DisplayRole && role != Qt::ToolTipRole))
        return {};
    return rows.at(index.row())[index.column()];
}
void EndpointModel::replace(QList<Row> data) {
    beginResetModel();
    rows = std::move(data);
    rowOf.clear();
    rowOf.reserve(rows.size());
    for (int row = 0; row < rows.size(); ++row)
        rowOf.insert(rows.at(row)[Name], row);
    endResetModel();
}
void EndpointModel::setValue(const QString &name, const QString &value) {
    const int row = rowFor(name);
    if (row < 0 || rows.at(row)[Value] == value)
        return;
    rows[row][Value] = value;
    const auto cell = index(row, Value);
    emit dataChanged(cell, cell, {Qt::DisplayRole, Qt::ToolTipRole});
}

Window::Window(bool selfTest) {
    buildWorkspace();
    timer.start();
    firmwarePanel->notify = [this](const QString &message) {
        if (!busy && !stream && !flashing)
            log(message);
    };
    if (!selfTest)
        QTimer::singleShot(4000, firmwarePanel, &FirmwarePanel::checkAtStartup);
    traceTimer.setSingleShot(true);
    connect(&traceTimer, &QTimer::timeout, this, &Window::flushTrace);
    pulse.setInterval(60);
    connect(&pulse, &QTimer::timeout, this, [this] {
        if (stream)
            send({{"op", "pulse"}}, false);
    });
    uiClock.setInterval(200);
    connect(&uiClock, &QTimer::timeout, this, [this] {
        if (ready && !busy && !recovery && !current.isEmpty() && timer.elapsed() - lastSample >= feedbackTimeoutMs) {
            current = {};
            setStatus("反馈超时", "warning");
            state->setText("等待设备反馈");
            for (auto card : cards)
                card->setText("—");
            refresh();
        }
    });
    auto check = [this] {
        if (autoUpdate->isChecked())
            updater.check();
    };
    auto checkTimer = new QTimer(this);
    connect(checkTimer, &QTimer::timeout, this, check);
    if (!selfTest && !STUDIO_GS_USB) {
        checkTimer->start(6 * 60 * 60 * 1000);
        if (QCoreApplication::arguments().contains("--update-failed"))
            updateStatus->setText("上次更新未完成，请重新下载安装包，并检查安装目录写权限。");
        else
            QTimer::singleShot(1200, this, check);
    }
    connect(&uiClock, &QTimer::timeout, this, [this] {
        if (!updater.pending() && (!ready || recovery || current.isEmpty()))
            uiClock.stop();
        if (updater.pending() && worker.state() == QProcess::NotRunning && !busy && !ready && !stream && !flashing &&
            !recording.isOpen() && !firmwarePanel->active() && !QApplication::activeModalWidget() &&
            !QApplication::activePopupWidget() && updater.apply())
            close();
    });

    worker.onEvent = [this](const QJsonObject &event) { handle(event); };
    connect(&worker, &QProcess::errorOccurred, this, [this](auto e) {
        if (e == QProcess::FailedToStart) {
            log(worker.errorString());
            ready = busy = stream = flashing = recovery = closing = false;
            setStatus("未连接");
            clearLive();
            refresh();
        }
    });
    connect(&worker, &QProcess::finished, this, [this](int code, QProcess::ExitStatus) {
        if (!closing && code && !fatalReported)
            log("连接已结束，请检查模块占用、接线及所选速率。");
        ready = busy = stream = recovery = flashing = closing = false;
        setStatus("未连接");
        clearLive();
        refresh();
    });
    connect(protocolBox, &QComboBox::currentIndexChanged, this, [this](int index) {
        const auto key = index == 1 ? "connection/legacyRate" : "connection/cyberbeastRate";
        const int saved = speedBox->findData(QSettings().value(key, 1000000).toInt());
        speedBox->setCurrentIndex(saved >= 0 ? saved : 0);
        refresh();
    });
    connect(modeBox, &QComboBox::currentIndexChanged, this, [this] { refresh(); });
    connect(node, &QSpinBox::valueChanged, this, [this] { refresh(); });
    refresh();
}
void Window::setStatus(const QString &text, const QString &tone) {
    if (status->text() != text)
        status->setText(text);
    if (status->property("tone").toString() != tone) {
        status->setProperty("tone", tone);
        status->style()->unpolish(status);
        status->style()->polish(status);
        status->update();
    }
}
QString Window::selected() const {
    const auto rows = table->selectionModel()->selectedRows(EndpointModel::Name);
    return rows.isEmpty() ? QString() : rows.constFirst().data().toString();
}
QJsonObject Window::values() const {
    QJsonObject v;
    v["group"] = group->isChecked() && group->isEnabled();
    v["mitRange"] = mitRange->currentData().toDouble();
    for (auto i = fields.begin(); i != fields.end(); ++i)
        v[i.key()] = i.value()->value();
    return v;
}
bool Window::confirm(QString text) {
    QMessageBox dialog(QMessageBox::Question, "确认操作", text, QMessageBox::Yes | QMessageBox::Cancel, this);
    dialog.setTextFormat(Qt::PlainText);
    dialog.setDefaultButton(QMessageBox::Cancel);
    return dialog.exec() == QMessageBox::Yes;
}
void Window::log(QString s) {
    notice->setText(s);
    notice->setVisible(!s.isEmpty());
    events->appendPlainText(QTime::currentTime().toString("HH:mm:ss") + "  " + s);
}
void Window::flushTrace() {
    if (pendingTrace.isEmpty())
        return;
    traceTimer.stop();
    raw->appendPlainText(pendingTrace.join('\n'));
    pendingTrace.clear();
}
void Window::refresh() {
    if (ready && !recovery && !current.isEmpty() && !uiClock.isActive())
        uiClock.start();
    if (stream && !pulse.isActive())
        pulse.start();
    else if (!stream)
        pulse.stop();
    bool active = worker.state() != QProcess::NotRunning;
    bool fresh = lastSample >= 0 && timer.elapsed() - lastSample < feedbackTimeoutMs;
    bool idle = ready && !busy && !stream && !recovery && !legacy;
    const int mode = modeBox->currentIndex();
    const bool positionMode = mode <= 1;
    const bool needsVelocity = mode == 0 || mode == 2;
    const bool hasPosition = current.value("pos").isDouble();
    const bool validFeedback =
        fresh && (!positionMode || hasPosition) && (!needsVelocity || current.value("vel").isDouble());
    record->setEnabled(ready && !recovery && !flashing && !closing && !recordDialog);
    usePosition->setEnabled(ready && fresh && hasPosition && positionMode);
    legacySend->setEnabled(ready && legacy && !busy);
    group->setEnabled(!stream && protocolBox->currentIndex() == 0 && modeBox->currentIndex() < 4 && node->value() < 8);
    if (!group->isEnabled() && !stream)
        group->setChecked(false);
    protocolBox->setDisabled(active);
    scan->setEnabled(!active && protocolBox->currentIndex() == 0);
    const auto connectLabel = protocolBox->currentIndex() == 1 ? "连接旧协议电机" : "连接电机";
    link->setText(active ? "断开连接" : connectLabel);
    link->setEnabled(!flashing && !closing);
    node->setDisabled(active);
    speedBox->setDisabled(active);
    start->setEnabled(idle && validFeedback && current.value("axis").toInt(-1) == 1 &&
                      current.value("fault").toInt(-1) == 0);
    apply->setEnabled(ready && stream && !busy && validFeedback);
    modeBox->setDisabled(stream || busy);
    mitRange->setDisabled(stream || busy);
    stop->setEnabled(active && ready && !recovery && !flashing && !closing);
    estop->setEnabled(stop->isEnabled() && !legacy);
    const int row = endpointModel->rowFor(selected());
    const auto type = endpointModel->index(row, EndpointModel::Type).data().toString();
    const auto access = endpointModel->index(row, EndpointModel::Access).data().toString();
    bool function = type == "function" || type == "void";
    readBtn->setEnabled(idle && !function && access.contains('r'));
    writeBtn->setEnabled(idle && !function && access.contains('w'));
    edit->setEnabled(writeBtn->isEnabled());
    actBtn->setEnabled(idle && function);
    backupBtn->setEnabled(idle);
    restoreBtn->setEnabled(idle);
    flashBtn->setEnabled(canFlash());
    firmwarePanel->setEnabled(!busy && !stream && !flashing);
    for (auto i = endpointActions.cbegin(); i != endpointActions.cend(); ++i)
        i.value()->setEnabled(idle && endpointModel->rowFor(i.key()) >= 0);
}
QStringList Window::plotEndpoints() const {
    QStringList names;
    for (auto box : signalBox) {
        const auto key = box->currentData().toString();
        if (key.startsWith("telemetry.") && !names.contains(key))
            names << key;
    }
    return names;
}
void Window::updateWatches() {
    if (!ready || recovery || legacy || closing)
        return;
    auto names = csvEndpoints + plotEndpoints();
    names.removeDuplicates();
    send({{"op", "watch"}, {"names", QJsonArray::fromStringList(names)}}, false);
}
void Window::clearLive() {
    if (recordDialog)
        recordDialog->reject();
    flushTrace();
    stopRecording();
    {
        QSignalBlocker quietFirst(signalBox[0]), quietSecond(signalBox[1]);
        constexpr int builtins = std::size(signalsList);
        for (int i = 0; i < 2; ++i)
            if (signalBox[i]->currentIndex() >= builtins)
                signalBox[i]->setCurrentIndex(defaultPlotSignals[i]);
        auto model = signalBox[0]->model();
        if (model->rowCount() > builtins)
            model->removeRows(builtins, model->rowCount() - builtins);
    }
    current = {};
    positionInitialized = false;
    lastSample = -1;
    endpointModel->replace({});
    edit->clear();
    version->clear();
    hardwareVersion.clear();
    firmwareVersion.clear();
    firmwarePanel->setDevice({}, {});
    state->clear();
    limitsText->clear();
    unknownMitRange = false;
    mitRange->hide();
    for (auto card : cards)
        card->setText("—");
    for (auto plot : plots)
        plot->clear();
}
void Window::connectDevice(bool boot, bool scanOnly) {
    fatalReported = false;
    legacy = !boot && protocolBox->currentIndex() == 1;
    clearLive();
    closing = false;
    busy = true;
    ready = false;
    recovery = boot;
    setStatus("正在连接…", "warning");
    int rate = speedBox->currentData().toInt();
    int data = rate > 1000000 ? rate : 0;
    worker.setProgram(QCoreApplication::applicationDirPath() + "/CBA03Link.exe");
    QStringList args{QString::number(node->value()), QString::number(boot ? 500000 : (data ? 1000000 : rate)),
                     QString::number(boot ? 0 : data),
                     scanOnly ? "scan"
                     : boot   ? "boot"
                     : legacy ? "auto-legacy"
                              : "auto-app"};
    if (!scanOnly && !boot)
        args.append(QSettings().value(legacy ? "connection/legacyRate" : "connection/cyberbeastRate").toString());
    worker.setArguments(args);
    worker.start();
    refresh();
    log(scanOnly ? "正在监听节点心跳…"
        : boot   ? "打开引导通道，等待选择固件"
        : legacy ? "正在读取旧协议变量…"
                 : "正在读取实机版本及端点表…");
}
void Window::disconnectDevice() {
    if (closing || worker.state() == QProcess::NotRunning)
        return;
    closing = busy = true;
    ready = stream = false;
    send({{"op", "quit"}}, false);
    setStatus("正在断开…", "warning");
    refresh();
    worker.closeWriteChannel();
}
void Window::send(QJsonObject c, bool markBusy) {
    if (worker.state() != QProcess::Running || (closing && c.value("op") != "quit"))
        return;
    worker.sendCommand(c);
    if (markBusy) {
        busy = true;
        refresh();
    }
}
void Window::copyPosition() {
    const auto pos = current.value("pos");
    if (pos.isDouble() && timer.elapsed() - lastSample < feedbackTimeoutMs) {
        fields["p"]->setValue(pos.toDouble() * (modeBox->currentIndex() == 1 ? 180.0 / std::numbers::pi : 1));
        positionInitialized = true;
    }
}
void Window::motion(bool update) {
    if (!update && !confirm("使能节点 " + QString::number(node->value()) +
                            "，以面板所填目标开始连续控制？请确认输出轴可安全运动。"))
        return;
    if (!(update ? apply : start)->isEnabled() || timer.elapsed() - lastSample >= feedbackTimeoutMs) {
        log("设备状态已变化，请核对反馈后重试");
        return;
    }
    send({{"op", update ? "update" : "start"}, {"mode", modeBox->currentIndex()}, {"values", values()}});
}
void Window::action(QString name) {
    if (endpointModel->rowFor(name) < 0) {
        log("当前固件没有此动作：" + name);
        return;
    }
    const bool reset = name == "action.erase_config" || name == "action.reset_config";
    const auto warning = reset ? QString("这会清除已有配置和标定数据，并重启设备。请先备份，操作后需要重新标定。")
                               : QString("校准、测量与闭环动作可能驱动输出轴。");
    if (confirm("在实际电机上执行 " + name + "？" + warning))
        send({{"op", "action"}, {"name", name}});
}
void Window::restoreConfiguration(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        log(file.errorString());
        return;
    }
    const auto bytes = file.read(maxLinkLineBytes + 1);
    if (file.error() != QFileDevice::NoError) {
        log(file.errorString());
        return;
    }
    if (bytes.size() > maxLinkLineBytes) {
        log("配置备份超过通信长度限制");
        return;
    }
    const auto backup = QJsonDocument::fromJson(bytes).object();
    const auto values = backup["values"].toObject();
    if (backup["format"] != "CBA03-config-1" || values.isEmpty()) {
        log("不支持的备份格式或内容为空");
        return;
    }
    QString board = backup["hardware"].toString();
    if (!backup.contains("hardware")) {
        // Earlier Studio backups stored both versions in the connection label.
        static const QRegularExpression previous(R"(^HW\s+(\d+\.\d+\.\d+)\s+FW\s+)");
        board = previous.match(backup["version"].toString()).captured(1);
    }
    if ((backup.contains("hardware") || !board.isEmpty()) && board != hardwareVersion) {
        log("配置备份与当前硬件版本不匹配");
        return;
    }
    const QJsonObject command{{"op", "restore"}, {"values", values}};
    if (QJsonDocument(command).toJson(QJsonDocument::Compact).size() > maxLinkLineBytes) {
        log("配置备份超过通信长度限制");
        return;
    }
    auto question = QString("将 %1 个配置项写入节点 %2 的 RAM 并读回核对？中途失败时已写入的项会保留。")
                        .arg(values.size())
                        .arg(node->value());
    if (board.isEmpty())
        question += "\n旧备份未注明硬件版本，请确认与当前设备匹配。";
    const auto next = values["config.can_id"].toString();
    if (!next.isEmpty() && next != QString::number(node->value()))
        question += "\n恢复后节点号将改为 " + next + "，请确认总线上该地址未被占用。";
    if (confirm(question) && restoreBtn->isEnabled())
        send(command);
}
bool Window::canFlash() const {
    if (!ready || busy || closing || flashing || legacy || stream || recordDialog || recording.isOpen())
        return false;
    return recovery ||
           (hardwareVersion == Cba03::hardware && lastSample >= 0 && timer.elapsed() - lastSample < feedbackTimeoutMs &&
            current.value("axis").toInt(-1) == 1 && current.value("fault").toInt(-1) == 0);
}
void Window::chooseFirmware() {
    auto path =
        QFileDialog::getOpenFileName(this, "选择 CBA03 应用固件", firmwarePanel->suggestedPath(), "固件 (*.bin *.hex)");
    if (path.isEmpty())
        return;
    QByteArray image;
    try {
        image = firmwareImage(path, firmwarePanel->expectedDigest(path));
    } catch (const std::exception &e) {
        log(QString::fromUtf8(e.what()));
        return;
    }
    if (!canFlash()) {
        log("连接或设备状态已改变，请确认电机空闲、无故障并停止记录");
        return;
    }
    const auto digest = QString::fromLatin1(firmwareSha256(image));
    auto target =
        recovery ? QString("引导模式无法读取硬件版本，请确认目标是 CBA03 4.2.89。")
                 : QString("节点 %1 · HW %2 · 当前 FW %3").arg(node->value()).arg(hardwareVersion, firmwareVersion);
    const auto build = firmwarePanel->buildDescription(path);
    if (!build.isEmpty())
        target += "\n" + build;
    if (!confirm(QString("%1\n%2\n应用镜像 %3 字节，擦除页 %4–%5。\nSHA-256  %6\n\n"
                         "请备份配置，总线只接这一台电机并保持供电。读回校验通过后会启动新固件。确认写入？")
                     .arg(target, path)
                     .arg(image.size())
                     .arg(Cba03::firstPage)
                     .arg(Cba03::firstPage + Cba03::pages(image.size()) - 1)
                     .arg(digest)))
        return;
    // Both modal dialogs run nested event loops. A lost connection must not latch the window in flashing mode.
    if (!canFlash() || worker.state() != QProcess::Running) {
        log("设备已断开或状态已改变，未开始升级");
        return;
    }
    flashing = true;
    send({{"op", "upgrade"}, {"path", path}, {"sha256", digest}});
}
void Window::recordToggle() {
    if (recording.isOpen()) {
        stopRecording();
        return;
    }
    if (!ready || recovery || flashing || closing) {
        log("请先连接电机");
        return;
    }
    if (recordDialog)
        return;
    // The Windows native modal loop can starve the control timer. Keep the workspace and stop keys available.
    auto dialog = new QFileDialog(this);
    dialog->setOptions(QFileDialog::DontUseNativeDialog | QFileDialog::DontUseCustomDirectoryIcons);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle("保存采样");
    dialog->setAcceptMode(QFileDialog::AcceptSave);
    dialog->setLabelText(QFileDialog::LookIn, "位置");
    dialog->setLabelText(QFileDialog::FileName, "文件名");
    dialog->setLabelText(QFileDialog::FileType, "文件类型");
    dialog->setLabelText(QFileDialog::Accept, "保存");
    dialog->setLabelText(QFileDialog::Reject, "取消");
    dialog->setNameFilter("CSV (*.csv)");
    dialog->setDefaultSuffix("csv");
    dialog->selectFile("CBA03.csv");
    for (auto action : {stop, estop}) {
        auto shortcut = new QShortcut(action->shortcut(), dialog);
        connect(shortcut, &QShortcut::activated, action, &QPushButton::click);
    }
    connect(dialog, &QFileDialog::fileSelected, this, &Window::startRecording);
    connect(dialog, &QDialog::finished, this, [this] {
        recordDialog.clear();
        refresh();
    });
    recordDialog = dialog;
    refresh();
    dialog->show();
}
void Window::startRecording(const QString &path) {
    // A session can end before a save path is selected.
    if (!ready || recovery || closing || flashing || recording.isOpen()) {
        log("设备状态已变化，未开始记录");
        return;
    }
    recording.setFileName(path);
    if (!recording.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        log(recording.errorString());
        return;
    }
    csvEndpoints = plotEndpoints();
    QByteArray header = "time_iso,pos_rad,vel_rad_s,iq_A,id_A,vbus_V,ibus_est_A,motor_C,fet_C,power_est_W,"
                        "mechanical_est_W,torque_est_Nm,axis,fault";
    for (const auto &name : csvEndpoints) {
        header += ',';
        auto key = name.toUtf8();
        if (key.contains(',') || key.contains('"') || key.contains('\r') || key.contains('\n'))
            key = '"' + key.replace("\"", "\"\"") + '"';
        header += key;
    }
    header += '\n';
    if (recording.write(header) != header.size() || !recording.flush()) {
        stopRecording(recording.errorString());
        return;
    }
    record->setText("结束记录");
    refresh();
}
void Window::recordSample(const QJsonObject &sample) {
    QByteArray line = QDateTime::currentDateTime().toString(Qt::ISODateWithMs).toLatin1();
    line.reserve(256);
    auto append = [&line](const QJsonValue &value) {
        line += ',';
        if (value.isDouble())
            line += QByteArray::number(value.toDouble(), 'g', 10);
    };
    for (const auto &signal : signalsList)
        append(sample.value(QLatin1StringView(signal.key)));
    append(sample["axis"]);
    append(sample["fault"]);
    for (const auto &name : csvEndpoints)
        append(sample[name]);
    line += '\n';
    if (recording.write(line) != line.size())
        stopRecording(recording.errorString());
}
void Window::stopRecording(QString error) {
    if (!recording.isOpen())
        return;
    if (error.isEmpty() && !recording.flush())
        error = recording.errorString();
    recording.close();
    record->setText("记录 CSV");
    csvEndpoints.clear();
    if (!error.isEmpty())
        log("CSV 写入失败：" + error);
    if (ready && !closing) {
        updateWatches();
        refresh();
    }
}
void Window::showEndpoints(const QJsonArray &list) {
    QList<EndpointModel::Row> rows;
    rows.reserve(list.size());
    for (auto item : list) {
        const auto o = item.toObject();
        const auto key = o["name"].toString();
        const auto type = o["type"].toString();
        const auto access = o["access"].toString();
        const auto unit = o["unit"].toString();
        if (key.startsWith("telemetry.") && access.contains('r') && type != "double" && !type.endsWith("64"))
            signalBox[0]->addItem(unit.isEmpty() ? key : key + " (" + unit + ")", key);
        QString range;
        if (o.contains("min") || o.contains("max"))
            range = QString("%1 … %2").arg(o["min"].toVariant().toString(), o["max"].toVariant().toString());
        rows.append({key, type, access, unit, range, {}});
    }
    endpointModel->replace(std::move(rows));
}
void Window::handle(const QJsonObject &o) {
    auto e = o["event"].toString();
    // Drain captured data and diagnostics, but never reopen control on a late ready/start.
    if (closing) {
        if (e == "sample" && recording.isOpen())
            recordSample(o);
        if (e != "frame" && e != "backup" && e != "value" && e != "warning" && e != "error" && e != "fatal")
            return;
    }
    if (e == "rateAttempt" || e == "rateDetected") {
        const int index = speedBox->findData(o["rate"].toInt());
        if (index >= 0) {
            if (e == "rateDetected") {
                speedBox->setCurrentIndex(index);
                log("已确认节点速率：" + speedBox->itemText(index));
            } else {
                setStatus("正在检测速率…", "warning");
                notice->setText((o["listen"].toBool() ? QString("正在监听 ") : QString("正在查询 ")) +
                                speedBox->itemText(index));
            }
        }
    } else if (e == "version") {
        hardwareVersion = o["hw"].toString();
        firmwareVersion = o["fw"].toString();
        firmwarePanel->setDevice(hardwareVersion, firmwareVersion);
        unknownMitRange = QVersionNumber::fromString(firmwareVersion) > QVersionNumber(1, 0, 6);
        mitRange->setCurrentIndex(0);
        mitRange->setVisible(unknownMitRange && modeBox->currentIndex() == 0);
        version->setText(QString("HW %1     FW %2").arg(hardwareVersion, firmwareVersion));
    } else if (e == "legacyready") {
        QSettings().setValue("connection/legacyRate", speedBox->currentData());
        ready = true;
        busy = false;
        setStatus("旧协议已连接", "online");
        limitsText->setText("旧协议指令位于 设置 → CAN 协议与兼容");
        log("收到旧协议变量回包");
        if (trace->isChecked())
            send({{"op", "trace"}, {"enabled", true}}, false);
    } else if (e == "ready") {
        QSettings().setValue("connection/cyberbeastRate", speedBox->currentData());
        showEndpoints(o["endpoints"].toArray());
        ready = true;
        busy = false;
        setStatus("已连接", "online");
        limitsText->setText(QString("减速比 %1   ·   %2")
                                .arg(o["gear"].toDouble())
                                .arg(o["calibrated"] == "true" ? "已校准" : "未校准"));
        log(QString("已读取 %1 个实机端点").arg(endpointModel->rowCount()));
        if (trace->isChecked())
            send({{"op", "trace"}, {"enabled", true}}, false);
    } else if (e == "sample") {
        const auto now = timer.elapsed();
        const bool stateChanged = current.isEmpty() || now - lastSample >= feedbackTimeoutMs ||
                                  o["axis"] != current.value("axis") || o["fault"] != current.value("fault");
        const bool hasPosition = o["pos"].isDouble();
        const bool feedbackChanged =
            hasPosition != current.value("pos").isDouble() || o["vel"].isDouble() != current.value("vel").isDouble();
        current = o;
        lastSample = now;
        if (stateChanged) {
            setStatus("在线", "online");
            state->setText(axisName(o["axis"].toInt(-1)) + "   ·   " + faultText(o["fault"].toInt(-1)));
        }
        if (!positionInitialized && hasPosition)
            copyPosition();
        for (auto i = cards.cbegin(); i != cards.cend(); ++i) {
            const auto value = o[i.key()];
            const int precision = i.key() == "pos" || i.key() == "iq" ? 3 : 2;
            i.value()->setText(value.isDouble() ? QString::number(value.toDouble(), 'f', precision) : QString("—"));
        }
        const double sampleSeconds = o["sampleMs"].toDouble(lastSample) / 1000.;
        for (int i = 0; i < 2; i++)
            if (auto value = o[signalBox[i]->currentData().toString()]; value.isDouble())
                plots[i]->add(sampleSeconds, value.toDouble());
        if (recording.isOpen())
            recordSample(o);
        if (!stateChanged && !feedbackChanged)
            return;
    } else if (e == "value") {
        QString key = o["name"].toString();
        const auto value = o["value"].toString();
        endpointModel->setValue(key, value);
        log(key + " = " + value);
    } else if (e == "frame") {
        // Use Link's timestamp when a batch spans multiple bus events.
        if (pendingTrace.isEmpty())
            traceTimer.start(33);
        if (pendingTrace.size() == raw->maximumBlockCount())
            pendingTrace.removeFirst();
        const auto stamp = o.value("timeMs").toInteger(-1);
        const auto time = stamp >= 0 ? QDateTime::fromMSecsSinceEpoch(stamp).time() : QTime::currentTime();
        pendingTrace.append(time.toString("HH:mm:ss.zzz") + "   " + o["dir"].toString() + "   " +
                            o["id"].toString().toUpper() + "   " + o["data"].toString());
        return;
    } else if (e == "backup") {
        QSaveFile file(backupPath);
        if (file.open(QIODevice::WriteOnly)) {
            auto bytes = QJsonDocument(QJsonObject{{"format", "CBA03-config-1"},
                                                   {"version", version->text()},
                                                   {"hardware", hardwareVersion},
                                                   {"values", o["values"]}})
                             .toJson();
            log(file.write(bytes) == bytes.size() && file.commit() ? "配置已备份：" + backupPath : file.errorString());
        } else
            log(file.errorString());
    } else if (e == "done") {
        auto op = o["op"].toString();
        if (op != "trace" && op != "watch")
            busy = false;
        if (op == "start")
            stream = true;
        if (op == "stop" || op == "estop")
            stream = false;
        if (QStringList{"start", "stop", "estop", "action", "restore", "update"}.contains(op))
            log("操作已发送：" + op + "，请核对设备反馈");
    } else if (e == "nodes") {
        auto ids = o["ids"].toArray();
        QStringList text;
        for (auto v : ids)
            text << QString::number(v.toInt());
        if (ids.size() == 1)
            node->setValue(ids.first().toInt());
        log(ids.isEmpty() ? "在所选速率下未收到节点心跳" : ("收到心跳的节点：" + text.join("、")));
    } else if (e == "node") {
        node->setValue(o["value"].toInt());
    } else if (e == "bootentered") {
        recovery = true;
        setStatus("正在通过 Bootloader 升级", "warning");
    } else if (e == "bootready") {
        ready = true;
        busy = false;
        setStatus("引导通道已打开", "online");
        log("请选择 CBA03 应用固件");
    } else if (e == "flashed") {
        log("应用区读回校验通过，已请求启动。请重新连接并核对固件版本、配置和标定状态。");
    } else if (e == "progress" || e == "warning") {
        log(o["text"].toString());
    } else if (e == "error" || e == "fatal") {
        fatalReported = e == "fatal";
        if (fatalReported)
            ready = false;
        busy = false;
        stream = false;
        flashing = false;
        log(o["text"].toString());
    }
    refresh();
}
void Window::closeEvent(QCloseEvent *e) {
    if (flashing) {
        log("固件擦写过程中请保持连接");
        e->ignore();
        return;
    }
    disconnectDevice();
    if (worker.state() != QProcess::NotRunning && !worker.waitForFinished(2500)) {
        worker.kill();
        worker.waitForFinished(1000);
    }
    e->accept();
}
