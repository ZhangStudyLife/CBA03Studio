#include "window.h"
#include "style.h"
#include "protocol.h"
#include <iostream>

namespace {
template <typename Predicate> void until(Predicate satisfied, const QString &message) {
    QElapsedTimer elapsed;
    elapsed.start();
    while (!satisfied() && elapsed.elapsed() < 4500) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(2);
    }
    require(satisfied(), message);
}
} // namespace

class WindowTest {
  public:
    static void workspace(Window &w) {
        auto nav = w.findChild<QListWidget *>("navigation");
        auto stack = w.findChild<QStackedWidget *>();
        auto title = w.findChild<QLabel *>("heading");
        require(nav && stack && title && nav->count() == 4 && stack->count() == 4, "unexpected workspace pages");
        auto settings = stack->widget(3);
        auto compatibility = settings->findChild<QToolButton *>("CAN 协议与兼容");
        require(compatibility && settings->isAncestorOf(w.protocolBox) && settings->isAncestorOf(w.legacySend) &&
                    !w.protocolBox->isVisibleTo(settings) && !w.legacySend->isVisibleTo(settings),
                "compatibility controls should be folded in settings");
        compatibility->setChecked(true);
        require(w.protocolBox->isVisibleTo(settings) && w.protocolBox->currentIndex() == 0 &&
                    w.group->isVisibleTo(settings) && !w.legacySend->isVisibleTo(settings),
                "default protocol controls");
        w.group->setChecked(true);
        w.protocolBox->setCurrentIndex(1);
        require(w.legacySend->isVisibleTo(settings) && !w.legacySend->isEnabled() && !w.group->isVisibleTo(settings) &&
                    !w.group->isChecked() && !w.scan->isEnabled(),
                "legacy protocol controls");
        compatibility->setChecked(false);
        require(!w.legacySend->isVisibleTo(settings) && w.protocolBox->currentIndex() == 1 &&
                    w.link->text().contains("旧协议"),
                "folding changed or concealed the selected connection mode");
        compatibility->setChecked(true);
        w.protocolBox->setCurrentIndex(0);
        require(!w.legacySend->isVisibleTo(settings) && w.scan->isEnabled(), "switch back to CyberBeast");
        compatibility->setChecked(false);
        auto service = stack->widget(2);
        auto diagnostics = service->findChild<QToolButton *>("高级维护与诊断");
        require(diagnostics && !w.trace->isVisibleTo(service) && !w.restoreBtn->isVisibleTo(service) &&
                    w.backupBtn->isVisibleTo(service) && w.flashBtn->isVisibleTo(service),
                "maintenance defaults");
        diagnostics->setChecked(true);
        require(w.events->isVisibleTo(service) && w.trace->isVisibleTo(service) && w.restoreBtn->isVisibleTo(service),
                "advanced maintenance controls");
        diagnostics->setChecked(false);
        for (int i = stack->count() - 1; i >= 0; --i) {
            nav->setCurrentRow(i);
            require(stack->currentIndex() == i && title->text() == nav->item(i)->text(),
                    "navigation did not select page");
        }
        require(!w.start->isEnabled() && !w.record->isEnabled() && !w.estop->isEnabled() && !w.pulse.isActive() &&
                    !w.uiClock.isActive(),
                "offline controls or unnecessary control timer");
        auto panel = w.firmwarePanel;
        require(!panel->active() && panel->check->isEnabled() && !panel->compile->isEnabled(),
                "unexpected source lookup");
        require(!panel->watch->isChecked(), "source checks must be opt-in");
        QJsonObject snapshot{{"version", "1.1.6"}, {"commit", QString(40, 'a')}, {"unreleased", false}};
        panel->acceptSource(snapshot);
        require(!panel->revisionChanged, "first check cannot identify a change");
        auto built = snapshot;
        panel->output = QDir::temp().filePath("older.bin");
        built["path"] = panel->output;
        built["sha256"] = QString(64, 'c');
        panel->acceptSource(built);
        const auto suggested = panel->suggestedPath();
        require(suggested == panel->output, "matching build not suggested");
        panel->output.clear();
        snapshot["commit"] = QString(40, 'b');
        panel->acceptSource(snapshot);
        require(panel->suggestedPath().isEmpty() && panel->expectedDigest(suggested) == QString(64, 'c') &&
                    panel->buildDescription(suggested).contains("aaaaaaaa"),
                "stale build offered for a new commit");
        require(panel->revisionChanged && w.notice->text().contains("bbbbbbbb"), "missed same-version revision");
        panel->acceptSource(snapshot);
        require(!panel->revisionChanged, "unchanged commit notified twice");
        w.notice->hide();
        panel->setDevice("4.2.89", "1.0.7");
        require(panel->summary->text().contains("上游版本较新") && panel->compile->isEnabled(), "firmware comparison");
        panel->setDevice("4.2.98", "1.1.5");
        require(!panel->compile->isEnabled(), "wrong board offered build");
        panel->source["unreleased"] = true;
        panel->setDevice("4.2.89", "1.0.7");
        require(!panel->compile->isEnabled(), "development build offered");
        panel->source = {};
        panel->setDevice({}, {});
        w.fields["v"]->setValue(1.25);
        w.modeBox->setCurrentIndex(2);
        require(w.values()["v"].toDouble() == 0, "MIT velocity reused as RPM");
        w.fields["v"]->setValue(-5);
        w.modeBox->setCurrentIndex(3);
        w.modeBox->setCurrentIndex(0);
        require(w.values()["v"].toDouble() == 1.25, "CSV RPM reused as rad/s");
        w.modeBox->setCurrentIndex(2);
        require(w.values()["v"].toDouble() == -5, "CSV target lost on mode change");
        w.modeBox->setCurrentIndex(0);
        w.fields["v"]->setValue(0);
        for (auto size : {QSize(1024, 650), QSize(1280, 800)}) {
            w.resize(size);
            w.show();
            QCoreApplication::processEvents();
            require(w.width() <= size.width() && w.height() <= size.height(), "workspace exceeds requested size");
            for (const auto &key : {"p", "v", "kp", "kd", "tau"}) {
                auto label = w.labels.value(key);
                require(label->width() >= label->sizeHint().width() &&
                            label->geometry().right() < w.fields.value(key)->x(),
                        "control label clipped");
            }
            for (auto control : {w.link, w.stop, w.estop})
                require(w.rect().contains(QRect(control->mapTo(&w, QPoint()), control->size())),
                        "global action outside window");
        }
        if (auto path = qEnvironmentVariable("STUDIO_PREVIEW_PATH"); !path.isEmpty()) {
            const QFileInfo target(path);
            for (int page = stack->count() - 1; page >= 0; --page) {
                nav->setCurrentRow(page);
                QCoreApplication::processEvents();
                QImage image(w.size(), QImage::Format_RGB32);
                w.render(&image);
                QString filename =
                    page ? target.dir().filePath(target.completeBaseName() + QString("-%1.png").arg(page)) : path;
                require(image.save(filename), "cannot save workspace preview");
            }
        }
        QTemporaryDir files;
        QFile samples(files.filePath("samples.csv"));
        require(files.isValid() && samples.open(QIODevice::WriteOnly) && samples.write("previous") == 8,
                "cannot prepare prior recording");
        samples.close();
        w.startRecording(samples.fileName());
        require(!w.recording.isOpen() && samples.size() == 8, "disconnected session truncated a prior recording");

        w.handle({{"event", "ready"},
                  {"gear", 9},
                  {"endpoints",
                   QJsonArray{QJsonObject{{"name", "config.gr"}, {"id", 2}, {"type", "float"}, {"access", "rw"}},
                              QJsonObject{{"name", "telemetry.iq"}, {"id", 3}, {"type", "float"}, {"access", "r"}},
                              QJsonObject{{"name", "action.save"}, {"id", 4}, {"type", "function"}}}}});
        auto parameters = w.table->model();
        w.table->setCurrentIndex(parameters->index(0, 0));
        require(w.writeBtn->isEnabled() && w.readBtn->isEnabled(), "endpoint permissions");
        w.edit->setText("11");
        w.filter->setText("Telemetry.");
        require(parameters->rowCount() == 1 && w.selected().isEmpty() && !w.readBtn->isEnabled() &&
                    !w.writeBtn->isEnabled() && w.edit->text().isEmpty(),
                "filter silently switched selected endpoint");
        w.table->setCurrentIndex(parameters->index(0, 2));
        require(w.selected() == "telemetry.iq" && w.readBtn->isEnabled() && !w.writeBtn->isEnabled(),
                "filtered endpoint permissions");
        w.handle({{"event", "value"}, {"name", "config.gr"}, {"value", "9"}});
        require(parameters->index(0, EndpointModel::Value).data().toString().isEmpty(),
                "readback applied to a different endpoint after filtering");
        w.filter->setText("config.");
        require(parameters->index(0, EndpointModel::Value).data().toString() == "9", "hidden readback lost");
        w.filter->setText("action.");
        w.table->setCurrentIndex(parameters->index(0, 0));
        require(w.actBtn->isEnabled() && !w.readBtn->isEnabled() && !w.writeBtn->isEnabled() &&
                    w.endpointActions.value("action.save")->isEnabled() &&
                    !w.endpointActions.value("action.calibrate")->isEnabled(),
                "device action permissions");
        w.filter->setText("missing");
        require(!w.actBtn->isEnabled() && !w.readBtn->isEnabled() && !w.writeBtn->isEnabled(),
                "hidden endpoint still actionable");
        w.handle({{"event", "version"}, {"hw", "4.2.98"}, {"fw", "1.1.6"}});
        w.handle({{"event", "sample"}, {"axis", 1}, {"fault", 0}, {"pos", 2.25}});
        require(!w.flashBtn->isEnabled(), "upgrade offered on different hardware");
        w.handle({{"event", "version"}, {"hw", "4.2.89"}, {"fw", "1.1.6"}});
        require(w.flashBtn->isEnabled(), "upgrade unavailable for idle CBA03");
        w.handle({{"event", "sample"}, {"axis", 1}, {"fault", 2}, {"pos", 2.25}});
        require(!w.flashBtn->isEnabled(), "upgrade offered on faulted motor");
        const QString csvKey = "telemetry.A,\"B\"";
        w.signalBox[0]->addItem(csvKey, csvKey);
        for (auto box : w.signalBox)
            box->setCurrentIndex(box->findData(csvKey));
        w.handle({{"event", "sample"}, {"axis", 1}, {"fault", 0}, {"pos", 2.25}});
        w.startRecording(samples.fileName());
        require(!w.flashBtn->isEnabled(), "upgrade available during CSV capture");
        require(w.recording.isOpen(), "failed to start CSV");
        w.handle({{"event", "sample"}, {"axis", 1}, {"pos", 2.25}, {csvKey, 3.5}});
        w.recordToggle();
        require(samples.open(QIODevice::ReadOnly) && samples.readLine().endsWith(",\"telemetry.A,\"\"B\"\"\"\n"),
                "CSV endpoint header quoting");
        const auto columns = samples.readLine().trimmed().split(',');
        require(columns.size() == 15 && columns[1] == "2.25" && columns[12] == "1" && columns[13].isEmpty() &&
                    columns[14] == "3.5",
                "incomplete feedback or duplicate chart selection changed the CSV schema");
        samples.close();
        w.signalBox[0]->setCurrentIndex(0);
        w.signalBox[1]->setCurrentIndex(2);
        w.handle({{"event", "sample"}, {"axis", 1}, {"fault", 0}, {"pos", 2.25}});
        require(!w.start->isEnabled(), "MIT offered with missing velocity");
        w.modeBox->setCurrentIndex(2);
        require(!w.start->isEnabled(), "CSV offered with missing velocity");
        w.modeBox->setCurrentIndex(1);
        require(w.start->isEnabled(), "CSP incorrectly requires velocity");
        w.modeBox->setCurrentIndex(0);
        w.handle({{"event", "sample"}, {"axis", 1}, {"fault", 0}, {"pos", 2.25}, {"vel", 0}});
        require(w.start->isEnabled() && w.usePosition->isEnabled() && w.cards["pos"]->text() == "2.250",
                "fresh sample");
        w.fields["p"]->setValue(1.5);
        w.handle({{"event", "sample"}, {"axis", 1}, {"fault", 0}, {"pos", QJsonValue::Null}, {"vel", 0}});
        require(!w.start->isEnabled() && !w.usePosition->isEnabled() && w.cards["pos"]->text() == "—",
                "position controls enabled without a measurement");
        w.handle({{"event", "sample"}, {"axis", 1}, {"fault", 0}, {"pos", 2.25}, {"vel", 0}});
        require(w.start->isEnabled() && w.usePosition->isEnabled() && w.fields["p"]->value() == 1.5,
                "position recovery lost the entered target");
        until([&] { return w.status->text() == "反馈超时"; }, "missing feedback timeout");
        require(!w.flashBtn->isEnabled(), "upgrade offered on stale feedback");
        require(!w.start->isEnabled() && !w.usePosition->isEnabled() && w.cards["pos"]->text() == "—" &&
                    !w.current.contains("pos"),
                "stale sample controls");
        w.modeBox->setCurrentIndex(1);
        require(!w.start->isEnabled() && w.fields["p"]->value() == 0, "stale MIT position reused as degrees");
        w.handle({{"event", "sample"}, {"axis", 1}, {"fault", 2}, {"pos", 1}});
        require(qAbs(w.fields["p"]->value() - 57.2958) < 0.00001, "first fresh CSP position not converted to degrees");
        w.modeBox->setCurrentIndex(0);
        require(w.fields["p"]->value() == 1, "MIT position not restored in radians");
        require(!w.start->isEnabled() && w.status->text() == "在线", "fault incorrectly permits control");
        w.handle({{"event", "sample"}, {"axis", 1}, {"fault", 0x180}, {"pos", 1}});
        require(!w.start->isEnabled() && w.state->text().contains("0x180 堵转 / 绕组热过载"),
                "stall and winding overload fault flags");
        w.handle({{"event", "sample"}, {"axis", 1}, {"pos", 1}});
        require(!w.start->isEnabled() && !w.state->text().contains("无故障"), "missing fault reported as healthy");
        for (int i = 0; i < 525; ++i)
            w.handle({{"event", "frame"}, {"dir", "RX"}, {"id", "1a"}, {"data", QString::number(i)}});
        require(w.raw->document()->isEmpty() && w.pendingTrace.size() == w.raw->maximumBlockCount(),
                "trace burst was not batched and bounded");
        until([&] { return w.pendingTrace.isEmpty(); }, "trace batch not displayed");
        require(w.raw->blockCount() == 400 && w.raw->document()->firstBlock().text().endsWith("RX   1A   125") &&
                    w.raw->document()->lastBlock().text().endsWith("RX   1A   524"),
                "trace burst lost ordering or newest frames");
        const qint64 stamp = 1700000000123;
        w.handle({{"event", "frame"}, {"dir", "TX"}, {"id", "1a"}, {"data", "ab"}, {"timeMs", stamp}});
        w.flushTrace();
        require(w.raw->document()->lastBlock().text().startsWith(
                    QDateTime::fromMSecsSinceEpoch(stamp).time().toString("HH:mm:ss.zzz")),
                "batched trace lost original timestamp");
        w.handle({{"event", "version"}, {"fw", "1.0.7"}});
        const int signal = w.signalBox[1]->findData("telemetry.iq");
        w.signalBox[1]->setCurrentIndex(signal);
        require(signal >= 0 && w.signalBox[0]->findData("telemetry.iq") == signal &&
                    w.signalBox[0]->currentData() == "pos",
                "chart selectors did not keep independent selections");
        w.recordToggle();
        require(w.recordDialog && !w.recordDialog->isModal() &&
                    w.recordDialog->testOption(QFileDialog::DontUseNativeDialog) && !w.record->isEnabled(),
                "save dialog can block control or open twice");
        QList<QKeySequence> shortcuts;
        for (auto key : w.recordDialog->findChildren<QShortcut *>())
            shortcuts.append(key->key());
        require(shortcuts.contains(w.stop->shortcut()) && shortcuts.contains(w.estop->shortcut()),
                "stop shortcuts absent from the save dialog");
        w.clearLive();
        require(!w.recordDialog && w.table->model()->rowCount() == 0 && w.limitsText->text().isEmpty() &&
                    w.mitRange->isHidden() && w.signalBox[0]->findData("telemetry.iq") < 0 &&
                    w.signalBox[1]->findData("telemetry.iq") < 0 && w.signalBox[1]->currentData() == "iq",
                "stale device details");
        w.recovery = w.busy = true;
        w.worker.start(QCoreApplication::applicationDirPath() + "/missing-worker.exe", QStringList{});
        until([&] { return !w.busy && !w.ready && !w.recovery; }, "worker launch failure did not reset session");
        require(w.status->text() == "未连接" && w.link->isEnabled() && !w.record->isEnabled(),
                "failed launch controls");
    }
    static void session(Window &w) {
        w.node->setValue(127);
        w.connectDevice();
        require(!w.stop->isEnabled() && !w.estop->isEnabled() && w.link->isEnabled(), "stop offered before handshake");
        until([&] { return w.ready && w.lastSample >= 0; }, "no descriptor or telemetry from simulated link");
        require(w.stop->isEnabled() && w.estop->isEnabled() && w.flashBtn->isEnabled(), "connected controls");
        require(w.table->model()->rowCount() == 17 && w.start->isEnabled() && w.cards["iq"]->text() == "2.500",
                "telemetry did not reach workspace");
        w.send({{"op", "write"}, {"name", "config.gr"}, {"value", "8"}});
        w.filter->setText("config.gr");
        const auto gearCell = w.table->model()->index(0, EndpointModel::Value);
        until([&] { return !w.busy && gearCell.data().toString() == "8"; },
              "write/readback did not reach parameter page");
        w.send({{"op", "read"}, {"name", "bad.endpoint"}});
        until([&] { return !w.busy && w.notice->text().contains("bad.endpoint"); }, "worker error lost");
        w.signalBox[0]->setCurrentIndex(w.signalBox[0]->findData("telemetry.test"));
        until([&] { return w.current.value("telemetry.test") == 2.5; }, "watch did not round trip");
        QTemporaryDir files;
        require(files.isValid(), "cannot create session output folder");
        w.startRecording(files.filePath("samples.csv"));
        auto headerBytes = w.recording.pos();
        until([&] { return w.recording.pos() > headerBytes; }, "no CSV samples");
        w.recordToggle();
        QFile csv(files.filePath("samples.csv"));
        require(csv.open(QIODevice::ReadOnly) && csv.readLine().endsWith(",telemetry.test\n") &&
                    csv.readLine().endsWith(",2.5\n"),
                "recorded endpoint mismatch");
        w.backupPath = files.filePath("settings.json");
        w.send({{"op", "backup"}});
        until([&] { return !w.busy && QFile::exists(w.backupPath); }, "no saved configuration");
        QFile backup(w.backupPath);
        require(backup.open(QIODevice::ReadOnly), "cannot read backup");
        auto saved = QJsonDocument::fromJson(backup.readAll()).object();
        require(saved.value("format") == "CBA03-config-1" && saved["hardware"] == w.hardwareVersion &&
                    saved["values"].toObject()["config.gr"] == "8",
                "backup contents");
        QFile invalidBackup(files.filePath("invalid.json"));
        auto reject = [&](const QByteArray &bytes, const QString &reason) {
            require(invalidBackup.open(QIODevice::WriteOnly) && invalidBackup.write(bytes) == bytes.size(),
                    "cannot write invalid backup");
            invalidBackup.close();
            w.restoreConfiguration(invalidBackup.fileName());
            require(!w.busy && w.notice->text().contains(reason), "invalid backup not rejected");
        };
        saved["hardware"] = "4.2.98";
        reject(QJsonDocument(saved).toJson(), "硬件版本不匹配");
        saved.remove("hardware");
        saved["version"] = "HW 4.2.98     FW 1.0.7";
        reject(QJsonDocument(saved).toJson(), "硬件版本不匹配");
        reject(QByteArray(maxLinkLineBytes + 1, ' '), "通信长度限制");
        w.send({{"op", "restore"}, {"values", QJsonObject{{"config.gr", "9"}}}});
        until([&] { return !w.busy; }, "restore did not complete");
        w.send({{"op", "read"}, {"name", "config.gr"}});
        until([&] { return !w.busy && gearCell.data().toString() == "9"; }, "restored value mismatch");
        w.modeBox->setCurrentIndex(4);
        w.send({{"op", "start"}, {"mode", 4}, {"values", w.values()}});
        until([&] { return w.stream && w.apply->isEnabled(); }, "simulated drive did not enable");
        require(w.pulse.isActive() && !w.mitRange->isEnabled(), "missing control timer or unlocked MIT scale");
        w.fields["amps"]->setValue(0.1);
        w.motion(true);
        until([&] { return !w.busy && w.stream; }, "target change failed");
        w.send({{"op", "stop"}});
        until([&] { return !w.stream && w.start->isEnabled(); }, "simulated drive did not return to idle");
        require(!w.pulse.isActive() && w.mitRange->isEnabled(), "control timer or MIT scale not reset after stop");
        w.trace->setChecked(true);
        until([&] { return w.raw->toPlainText().contains("RX") && w.raw->toPlainText().contains("TX"); },
              "missing CAN trace");
        auto disconnect = [&] {
            w.disconnectDevice();
            require(!w.ready && !w.start->isEnabled() && !w.record->isEnabled() && !w.stop->isEnabled() &&
                        !w.estop->isEnabled() && !w.legacySend->isEnabled() && !w.flashBtn->isEnabled(),
                    "commands remain available after the worker input is closed");
            if (w.worker.state() != QProcess::NotRunning) {
                if (w.recording.isOpen()) {
                    const auto bytes = w.recording.pos();
                    w.handle({{"event", "sample"}, {"axis", 1}, {"fault", 0}, {"pos", 3}});
                    require(w.recording.pos() > bytes && !w.ready, "late sample was lost or reopened controls");
                }
                w.handle({{"event", "done"}, {"op", "start"}});
                require(!w.link->isEnabled() && !w.stream && !w.pulse.isActive(),
                        "late acknowledgement restarted control while disconnecting");
            }
            until([&] { return w.worker.state() == QProcess::NotRunning && !w.ready; }, "link did not disconnect");
            require(w.status->text() == "未连接" && !w.start->isEnabled() && !w.recording.isOpen() &&
                        w.table->model()->rowCount() == 0,
                    "disconnect retained active state");
        };
        w.startRecording(files.filePath("shutdown.csv"));
        require(w.recording.isOpen(), "cannot start recording before disconnect");
        disconnect();
        w.protocolBox->setCurrentIndex(1);
        w.connectDevice();
        until([&] { return w.legacySend->isEnabled() && w.lastSample >= 0; }, "legacy handshake or sampling");
        require(!w.protocolBox->isEnabled() && !w.start->isEnabled() && !w.estop->isEnabled(),
                "wrong controls on legacy channel");
        w.send({{"op", "legacy"}, {"opcode", 5}, {"a", 0}, {"b", 1}});
        until([&] { return !w.busy && w.events->toPlainText().contains("旧协议变量 0 / 1 = 1 / 0"); },
              "legacy variable readback lost");
        disconnect();
        require(w.protocolBox->isEnabled(), "protocol remained locked after disconnect");
        w.connectDevice(true);
        until([&] { return w.ready && w.recovery; }, "bootloader handshake");
        require(w.flashBtn->isEnabled() && !w.record->isEnabled() && !w.start->isEnabled(), "bootloader controls");
        disconnect();
    }
};

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir settings;
    if (!settings.isValid())
        return 2;
    app.setOrganizationName("CBA03StudioTests");
    app.setApplicationName("WorkspaceTests");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    applyStudioStyle(app);
    Window w(true);
    try {
        if (app.arguments().contains("--session"))
            WindowTest::session(w);
        else
            WindowTest::workspace(w);
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        w.close();
        return 1;
    }
}
