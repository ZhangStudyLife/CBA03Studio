#include "window.h"
#include "firmware.h"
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
    uiClock.start();
    auto check = [this] {
        if (autoUpdate->isChecked())
            updater.check();
    };
    auto checkTimer = new QTimer(this);
    connect(checkTimer, &QTimer::timeout, this, check);
    if (!selfTest) {
        checkTimer->start(6 * 60 * 60 * 1000);
        if (QCoreApplication::arguments().contains("--update-failed"))
            updateStatus->setText("上次安装未完成，当前版本已重新打开。请检查安装目录写权限并重试。");
        else
            QTimer::singleShot(1200, this, check);
    }
    connect(&uiClock, &QTimer::timeout, this, [this] {
        if (updater.pending() && worker.state() == QProcess::NotRunning && !busy && !ready && !stream && !flashing &&
            !recording.isOpen() && !firmwarePanel->active() && !QApplication::activeModalWidget() &&
            !QApplication::activePopupWidget() && updater.apply())
            close();
    });

    worker.onEvent = [this](const QJsonObject &event) { handle(event); };
    connect(&worker, &QProcess::errorOccurred, this, [this](auto e) {
        if (e == QProcess::FailedToStart) {
            log(worker.errorString());
            ready = busy = stream = flashing = recovery = false;
            setStatus("未连接");
            clearLive();
            refresh();
        }
    });
    connect(&worker, &QProcess::finished, this, [this](int code, QProcess::ExitStatus) {
        if (!closing && code && !fatalReported)
            log("连接已结束，请检查模块占用、接线及所选速率。");
        ready = busy = stream = recovery = flashing = false;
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
    return QMessageBox::question(this, "确认操作", text, QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) ==
           QMessageBox::Yes;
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
    if (stream && !pulse.isActive())
        pulse.start();
    else if (!stream)
        pulse.stop();
    bool active = worker.state() != QProcess::NotRunning;
    bool fresh = lastSample >= 0 && timer.elapsed() - lastSample < feedbackTimeoutMs;
    bool idle = ready && !busy && !stream && !recovery && !legacy;
    const bool positionMode = modeBox->currentIndex() <= 1;
    const bool hasPosition = current.value("pos").isDouble();
    const bool validFeedback = fresh && (!positionMode || hasPosition);
    record->setEnabled(ready && !recovery && !flashing);
    usePosition->setEnabled(ready && fresh && hasPosition && positionMode);
    legacySend->setEnabled(ready && legacy && !busy);
    group->setEnabled(!stream && protocolBox->currentIndex() == 0 && modeBox->currentIndex() < 4 && node->value() < 8);
    if (!group->isEnabled() && !stream)
        group->setChecked(false);
    protocolBox->setDisabled(active);
    scan->setEnabled(!active && protocolBox->currentIndex() == 0);
    const auto connectLabel = protocolBox->currentIndex() == 1 ? "连接旧协议电机" : "连接电机";
    link->setText(active ? "断开连接" : connectLabel);
    link->setEnabled(!flashing);
    node->setDisabled(active);
    speedBox->setDisabled(active);
    start->setEnabled(idle && validFeedback && current.value("axis").toInt(-1) == 1 &&
                      current.value("fault").toInt(-1) == 0);
    apply->setEnabled(ready && stream && !busy && validFeedback);
    modeBox->setDisabled(stream || busy);
    stop->setEnabled(active && !recovery && !flashing);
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
void Window::updateWatches() {
    if (!ready || recovery || legacy)
        return;
    QStringList names = csvEndpoints;
    for (auto box : signalBox)
        if (box->currentData().toString().startsWith("telemetry."))
            names << box->currentData().toString();
    names.removeDuplicates();
    send({{"op", "watch"}, {"names", QJsonArray::fromStringList(names)}}, false);
}
void Window::clearLive() {
    flushTrace();
    csvEndpoints.clear();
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
    if (recording.isOpen()) {
        recording.close();
        record->setText("记录 CSV");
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
    if (worker.state() == QProcess::NotRunning)
        return;
    closing = true;
    stream = false;
    pulse.stop();
    send({{"op", "quit"}}, false);
    worker.closeWriteChannel();
}
void Window::send(QJsonObject c, bool markBusy) {
    if (worker.state() != QProcess::Running)
        return;
    worker.sendCommand(c);
    if (markBusy) {
        busy = true;
        refresh();
    }
}
void Window::copyPosition() {
    const auto pos = current.value("pos");
    if (pos.isDouble() && timer.elapsed() - lastSample < feedbackTimeoutMs)
        fields["p"]->setValue(pos.toDouble() * (modeBox->currentIndex() == 1 ? 180.0 / std::numbers::pi : 1));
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
bool Window::canFlash() const {
    if (!ready || busy || closing || flashing || legacy || stream || recording.isOpen())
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
    const auto target =
        recovery ? QString("引导模式无法读取硬件版本，请确认目标是 CBA03 4.2.89。")
                 : QString("节点 %1 · HW %2 · 当前 FW %3").arg(node->value()).arg(hardwareVersion, firmwareVersion);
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
        recording.close();
        record->setText("记录 CSV");
        csvEndpoints.clear();
        updateWatches();
        refresh();
        return;
    }
    if (!ready || recovery) {
        log("请先连接电机");
        return;
    }
    auto path = QFileDialog::getSaveFileName(this, "保存采样", "CBA03.csv", "CSV (*.csv)");
    if (!path.isEmpty())
        startRecording(path);
}
void Window::startRecording(const QString &path) {
    recording.setFileName(path);
    if (!recording.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        log(recording.errorString());
        return;
    }
    csvEndpoints.clear();
    for (auto box : signalBox)
        if (box->currentData().toString().startsWith("telemetry."))
            csvEndpoints << box->currentData().toString();
    csvEndpoints.removeDuplicates();
    recording.write("time_iso,pos_rad,vel_rad_s,iq_A,id_A,vbus_V,ibus_est_A,motor_C,fet_C,power_est_W,"
                    "mechanical_est_W,torque_est_Nm,axis,fault");
    for (const auto &name : csvEndpoints)
        recording.write("," + name.toUtf8());
    recording.write("\n");
    record->setText("结束记录");
    refresh();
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
        const bool positionValidityChanged = hasPosition != current.value("pos").isDouble();
        current = o;
        lastSample = now;
        if (stateChanged) {
            setStatus("在线", "online");
            state->setText(axisName(o["axis"].toInt(-1)) + "   ·   " + faultText(o["fault"].toInt(-1)));
        }
        if (!positionInitialized && hasPosition) {
            copyPosition();
            positionInitialized = true;
        }
        for (auto i = cards.cbegin(); i != cards.cend(); ++i) {
            const auto value = o[i.key()];
            const int precision = i.key() == "pos" || i.key() == "iq" ? 3 : 2;
            i.value()->setText(value.isDouble() ? QString::number(value.toDouble(), 'f', precision) : QString("—"));
        }
        const double sampleSeconds = o["sampleMs"].toDouble(lastSample) / 1000.;
        for (int i = 0; i < 2; i++)
            if (auto value = o[signalBox[i]->currentData().toString()]; value.isDouble())
                plots[i]->add(sampleSeconds, value.toDouble());
        if (recording.isOpen()) {
            QStringList vals = {QDateTime::currentDateTime().toString(Qt::ISODateWithMs)};
            for (auto s : signalsList)
                vals << (o[s.key].isDouble() ? QString::number(o[s.key].toDouble(), 'g', 10) : QString());
            vals << QString::number(o["axis"].toInt()) << QString::number(o["fault"].toInt());
            for (const auto &key : csvEndpoints)
                vals << (o[key].isDouble() ? QString::number(o[key].toDouble(), 'g', 10) : QString());
            if (recording.write((vals.join(',') + "\n").toUtf8()) < 0) {
                log(recording.errorString());
                recordToggle();
            }
        }
        if (!stateChanged && !positionValidityChanged)
            return;
    } else if (e == "value") {
        QString key = o["name"].toString();
        const auto value = o["value"].toString();
        endpointModel->setValue(key, value);
        log(key + " = " + value);
    } else if (e == "frame") {
        // Timestamp on receipt, then lay out one bounded batch per display update.
        if (pendingTrace.isEmpty())
            traceTimer.start(33);
        if (pendingTrace.size() == raw->maximumBlockCount())
            pendingTrace.removeFirst();
        pendingTrace.append(QTime::currentTime().toString("HH:mm:ss.zzz") + "   " + o["dir"].toString() + "   " +
                            o["id"].toString().toUpper() + "   " + o["data"].toString());
        return;
    } else if (e == "backup") {
        QSaveFile file(backupPath);
        if (file.open(QIODevice::WriteOnly)) {
            auto bytes =
                QJsonDocument(
                    QJsonObject{{"format", "CBA03-config-1"}, {"version", version->text()}, {"values", o["values"]}})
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
