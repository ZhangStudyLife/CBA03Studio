#include "window.h"
#include "can_rates.h"
#include "version.h"
#include <algorithm>
#include <cmath>
#include <numbers>
namespace {
struct Signal {
    const char *key, *name, *unit;
};
constexpr Signal signalsList[] = {{"pos", "输出轴位置", "rad"},
                                  {"vel", "输出轴速度", "rad/s"},
                                  {"iq", "Iq 电流", "A"},
                                  {"id", "Id 电流", "A"},
                                  {"vbus", "母线电压", "V"},
                                  {"ibus", "母线电流（估算）", "A"},
                                  {"motorTemp", "电机温度", "°C"},
                                  {"fetTemp", "驱动温度", "°C"},
                                  {"power", "电功率（估算）", "W"},
                                  {"mechanical", "机械功率（估算）", "W"},
                                  {"torque", "输出轴力矩（估算）", "N·m"}};
QString faultText(int f) {
    if (f == 0)
        return "无故障";
    QStringList list;
    const QStringList labels = {"过压", "过流", "急停", "位置误差", "欠压", "驱动过温", "电机过温"};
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
QPushButton *button(QString text, QBoxLayout *box, const std::function<void()> &action) {
    auto b = new QPushButton(text);
    box->addWidget(b);
    QObject::connect(b, &QPushButton::clicked, b, action);
    return b;
}
} // namespace
Window::Window(bool selfTest) {
    setWindowTitle("CBA03 Studio · 关节工作台");
    resize(1170, 800);
    auto root = new QWidget;
    root->setObjectName("page");
    setCentralWidget(root);
    auto col = new QVBoxLayout(root);
    col->setContentsMargins(18, 13, 18, 12);
    auto head = new QHBoxLayout;
    col->addLayout(head);
    auto seal = new QLabel;
    seal->setFixedSize(40, 40);
    seal->setPixmap(windowIcon().pixmap(40, 40));
    head->addWidget(seal);
    auto titles = new QVBoxLayout;
    titles->setSpacing(0);
    head->addLayout(titles);
    auto title = new QLabel("CBA03 Studio");
    title->setStyleSheet("font-family:Segoe UI;font-size:27px;font-weight:600;color:#161616");
    titles->addWidget(title);
    auto subtitle = new QLabel("关节电机  /  CAN 监测与控制");
    subtitle->setStyleSheet("color:#5e5e5e;font-size:12px");
    titles->addWidget(subtitle);
    head->addSpacing(12);
    status = new QLabel("未连接");
    head->addWidget(status);
    head->addStretch();
    version = new QLabel;
    head->addWidget(version);
    auto connection = new QHBoxLayout;
    col->addLayout(connection);
    connection->addWidget(new QLabel("达妙 USB2CANFD   节点"));
    node = new QSpinBox;
    node->setRange(1, 127);
    connection->addWidget(node);
    protocolBox = new QComboBox;
    protocolBox->addItems({"CyberBeast · 扩展帧", "旧协议 · 标准帧"});
    connection->addWidget(protocolBox);
    speedBox = new QComboBox;
    for (int rate : classicRates) {
        auto label = rate == 1000000 ? QString("1 Mbit/s") : QString("%1 kbit/s").arg(rate / 1000.);
        speedBox->addItem("Classic · " + label, rate);
    }
    for (int rate : fdRates)
        speedBox->addItem(QString("FD · 1M / %1M").arg(rate / 1000000), rate);
    const int savedSpeed = speedBox->findData(QSettings().value("connection/cyberbeastRate", 1000000).toInt());
    if (savedSpeed >= 0)
        speedBox->setCurrentIndex(savedSpeed);
    speedBox->setToolTip("连接时自动检测速率；可按需指定优先尝试的速率");
    connection->addWidget(speedBox);
    scan = button("查找节点", connection, [this] { connectDevice(false, true); });
    link = button("连接电机", connection, [this] {
        if (worker.state() == QProcess::NotRunning)
            connectDevice();
        else
            disconnectDevice();
    });
    link->setObjectName("connect");
    connection->addStretch();
    state = new QLabel("—");
    connection->addWidget(state);
    stop = button("停止 / 失能", connection, [this] {
        stream = false;
        send({{"op", "stop"}});
    });
    stop->setShortcut(QKeySequence("F6"));
    estop = button("总线急停", connection, [this] {
        stream = false;
        send({{"op", "estop"}});
    });
    estop->setObjectName("estop");
    estop->setShortcut(QKeySequence("F12"));
    auto tabs = new QTabWidget;
    col->addWidget(tabs, 1);
    tabs->addTab(monitorPage(), "实时监测与控制");
    tabs->addTab(parameterPage(), "设备参数与动作");
    tabs->addTab(servicePage(), "维护与报文");
    tabs->addTab(legacyPage(), "旧协议工具");
    tabs->addTab(settingsPage(), "设置");
    notice = new QLabel("打开模块前，请在达妙 DMTool 中关闭设备。");
    notice->setWordWrap(true);
    col->addWidget(notice);
    timer.start();
    pulse.setInterval(60);
    connect(&pulse, &QTimer::timeout, this, [this] {
        if (stream)
            send({{"op", "pulse"}}, false);
    });
    pulse.start();
    uiClock.setInterval(200);
    connect(&uiClock, &QTimer::timeout, this, [this] {
        if (ready && !busy && !recovery && lastSample >= 0 && timer.elapsed() - lastSample > 700) {
            status->setText("反馈超时");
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
            !recording.isOpen() && !QApplication::activeModalWidget() && !QApplication::activePopupWidget() &&
            updater.apply())
            close();
    });

    connect(&worker, &QProcess::readyReadStandardOutput, this, [this] {
        incoming += worker.readAllStandardOutput();
        int nl;
        while ((nl = incoming.indexOf('\n')) >= 0) {
            auto line = incoming.left(nl).trimmed();
            incoming.remove(0, nl + 1);
            if (line.startsWith("CBA "))
                handle(QJsonDocument::fromJson(line.mid(4)).object());
        }
    });
    connect(&worker, &QProcess::errorOccurred, this, [this](auto e) {
        if (e == QProcess::FailedToStart) {
            log(worker.errorString());
            ready = busy = stream = flashing = false;
            refresh();
        }
    });
    connect(&worker, &QProcess::finished, this, [this](int code, QProcess::ExitStatus) {
        if (!closing && code && !fatalReported)
            log("连接已结束，请检查模块占用、接线及所选速率。");
        ready = busy = stream = recovery = flashing = false;
        status->setText("未连接");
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
    refresh();
}
QWidget *Window::settingsPage() {
    auto page = new QWidget;
    auto layout = new QVBoxLayout(page);
    auto updates = new QGroupBox("软件更新");
    auto u = new QVBoxLayout(updates);
    u->addWidget(new QLabel("CBA03 Studio   v" STUDIO_VERSION "   ·   Windows x64"));
    autoUpdate = new QCheckBox("自动检查并安装稳定版更新");
    autoUpdate->setChecked(QSettings().value("updates/automatic", true).toBool());
    u->addWidget(autoUpdate);
    auto stateRow = new QHBoxLayout;
    button("检查并更新", stateRow, [this] { updater.check(); });
    updateStatus = new QLabel("电机连接期间会推迟安装。");
    updateStatus->setWordWrap(true);
    stateRow->addWidget(updateStatus, 1);
    u->addLayout(stateRow);
    layout->addWidget(updates);
    updater.report = [this](QString message) { updateStatus->setText(message); };
    connect(autoUpdate, &QCheckBox::toggled, this, [this](bool enabled) {
        QSettings().setValue("updates/automatic", enabled);
        if (enabled)
            updater.check();
        else {
            updater.cancel();
            updateStatus->setText("已关闭自动更新");
        }
    });
    auto project = new QGroupBox("GitHub");
    auto links = new QHBoxLayout(project);
    button("作者主页 · ZhangStudyLife", links,
           [] { QDesktopServices::openUrl(QUrl("https://github.com/ZhangStudyLife")); });
    button("☆  给 CBA03 Studio 点星", links,
           [] { QDesktopServices::openUrl(QUrl("https://github.com/" STUDIO_REPOSITORY)); });
    links->addStretch();
    layout->addWidget(project);
    layout->addStretch();
    return page;
}
QWidget *Window::monitorPage() {
    auto page = new QWidget;
    auto row = new QHBoxLayout(page);
    auto left = new QVBoxLayout;
    row->addLayout(left, 3);
    auto tiles = new QGridLayout;
    left->addLayout(tiles);
    int n = 0;
    for (int idx : {0, 1, 2, 4, 6, 7}) {
        auto s = signalsList[idx];
        auto box = new QGroupBox(QString("%1 · %2").arg(s.name, s.unit));
        auto l = new QVBoxLayout(box);
        auto val = new QLabel("—");
        val->setStyleSheet("font-family:Segoe UI;font-size:26px;font-weight:600;color:#161616");
        l->addWidget(val);
        cards[s.key] = val;
        tiles->addWidget(box, n / 3, n % 3);
        n++;
    }
    for (int i = 0; i < 2; i++) {
        auto bar = new QHBoxLayout;
        left->addLayout(bar);
        auto box = new QComboBox;
        for (const auto &s : signalsList)
            box->addItem(QString("%1 (%2)").arg(s.name, s.unit), s.key);
        signalBox[i] = box;
        box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        box->setMinimumContentsLength(23);
        box->setCurrentIndex(i == 0 ? 0 : 2);
        bar->addWidget(box);
        bar->addStretch();
        if (!i)
            record = button("记录 CSV", bar, [this] { recordToggle(); });
        plots[i] = new Plot;
        left->addWidget(plots[i], 1);
        connect(box, &QComboBox::currentIndexChanged, this, [this, i] {
            plots[i]->clear();
            updateWatches();
        });
    }
    auto panel = new QGroupBox("单关节控制");
    panel->setMinimumWidth(290);
    auto form = new QVBoxLayout(panel);
    row->addWidget(panel, 1);
    form->addWidget(new QLabel("控制模式"));
    modeBox = new QComboBox;
    modeBox->addItems({"MIT 力位混合", "位置 CSP", "速度 CSV", "输出轴力矩", "电机 q 轴电流"});
    form->addWidget(modeBox);
    auto grid = new QFormLayout;
    form->addLayout(grid);
    const QStringList keys = {"p", "v", "kp", "kd", "tau", "i", "rpm", "amps"};
    const QStringList names = {"位置", "速度", "Kp", "Kd", "输出力矩 (N·m)", "限流 (A)", "限速 (rpm)", "目标电流 (A)"};
    for (int k = 0; k < keys.size(); k++) {
        auto box = new QDoubleSpinBox;
        box->setDecimals(4);
        box->setRange(-100000, 100000);
        box->setSingleStep(.1);
        if (k == 2 || k == 3 || k == 5 || k == 6)
            box->setMinimum(0);
        if (k == 5)
            box->setValue(0.5);
        if (k == 6)
            box->setValue(3);
        auto lab = new QLabel(names[k]);
        fields[keys[k]] = box;
        labels[keys[k]] = lab;
        grid->addRow(lab, box);
    }
    auto showMode = [this] {
        int m = modeBox->currentIndex();
        QStringList keys;
        switch (m) {
        case 0:
            keys = {"p", "v", "kp", "kd", "tau"};
            break;
        case 1:
            keys = {"p", "rpm", "i"};
            break;
        case 2:
            keys = {"v", "i"};
            break;
        case 3:
            keys = {"tau"};
            break;
        default:
            keys = {"amps"};
        }
        for (auto i = fields.begin(); i != fields.end(); i++) {
            i.value()->setVisible(keys.contains(i.key()));
            labels[i.key()]->setVisible(keys.contains(i.key()));
        }
        labels["p"]->setText(m == 1 ? "输出位置 (°)" : "输出位置 (rad)");
        labels["v"]->setText(m == 2 ? "输出速度 (rpm)" : "输出速度 (rad/s)");
        if (current.contains("pos"))
            fields["p"]->setValue(current["pos"].toDouble() * (m == 1 ? 180.0 / std::numbers::pi : 1));
    };
    mitRange = new QComboBox;
    mitRange->addItem("选择此固件构建的 MIT 位置量程", 0);
    mitRange->addItem("旧构建 ±1 rad", 1.0);
    mitRange->addItem("新版 ±12.5 rad", 12.5);
    mitRange->setVisible(false);
    form->addWidget(mitRange);
    connect(modeBox, &QComboBox::currentIndexChanged, this,
            [this] { mitRange->setVisible(modeBox->currentIndex() == 0 && unknownMitRange); });
    connect(modeBox, &QComboBox::currentIndexChanged, this, showMode);
    showMode();
    button("将当前位置填入目标", form, [this] {
        if (current.contains("pos"))
            fields["p"]->setValue(current["pos"].toDouble() *
                                  (modeBox->currentIndex() == 1 ? 180.0 / std::numbers::pi : 1));
    });
    group = new QCheckBox("按节点位掩码广播");
    group->setToolTip("只选择当前节点，支持节点 1–7 的 MIT、位置、速度和力矩模式");
    form->addWidget(group);
    form->addSpacing(10);
    start = button("使能并开始周期控制", form, [this] { motion(false); });
    apply = button("应用新的目标", form, [this] { motion(true); });
    limitsText = new QLabel("连接后读取设备描述符及标定状态。");
    limitsText->setWordWrap(true);
    form->addWidget(limitsText);
    form->addStretch();
    return page;
}
QWidget *Window::parameterPage() {
    auto page = new QWidget;
    auto l = new QVBoxLayout(page);
    filter = new QLineEdit;
    filter->setPlaceholderText("筛选端点，例如 config、telemetry、action.calibrate");
    l->addWidget(filter);
    table = new QTableWidget(0, 6);
    table->setHorizontalHeaderLabels({"设备端点", "类型", "权限", "单位", "范围", "实机读值"});
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setAlternatingRowColors(true);
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table->verticalHeader()->hide();
    l->addWidget(table, 1);
    connect(filter, &QLineEdit::textChanged, this, [this](const QString &v) {
        for (int i = 0; i < table->rowCount(); i++)
            table->setRowHidden(i, !table->item(i, 0)->text().contains(v, Qt::CaseInsensitive));
    });
    connect(table, &QTableWidget::itemSelectionChanged, this, [this] {
        edit->clear();
        refresh();
    });
    auto bar = new QHBoxLayout;
    l->addLayout(bar);
    edit = new QLineEdit;
    edit->setPlaceholderText("输入新值");
    bar->addWidget(edit, 1);
    readBtn = button("读取", bar, [this] { send({{"op", "read"}, {"name", selected()}}); });
    writeBtn = button("写入并读回", bar, [this] {
        auto name = selected();
        if (confirm("写入 " + name + " = " + edit->text() + "？"))
            send({{"op", "write"}, {"name", name}, {"value", edit->text()}});
    });
    actBtn = button("执行所选动作", bar, [this] { action(selected()); });
    return page;
}
QWidget *Window::legacyPage() {
    auto page = new QWidget;
    auto layout = new QVBoxLayout(page);
    auto form = new QFormLayout;
    layout->addLayout(form);
    legacyOp = new QComboBox;
    legacyOp->addItems({"MIT 打包指令（8 字节）", "位置与速度", "位置与速度增益", "前馈力矩", "设置回包变量",
                        "读取变量", "进入电机模式", "返回空闲", "设置零位"});
    legacyOp->setCurrentIndex(5);
    form->addRow("旧协议操作", legacyOp);
    legacyA = new QDoubleSpinBox;
    legacyB = new QDoubleSpinBox;
    for (auto spin : {legacyA, legacyB}) {
        spin->setRange(-100000, 100000);
        spin->setDecimals(4);
    }
    legacyB->setValue(1);
    legacyALabel = new QLabel;
    legacyBLabel = new QLabel;
    form->addRow(legacyALabel, legacyA);
    form->addRow(legacyBLabel, legacyB);
    legacyHex = new QLineEdit;
    legacyHex->setPlaceholderText("8 个十六进制字节");
    form->addRow(legacyHex);
    auto show = [this](int op) {
        QStringList a = {"", "输出位置 (rad)", "Kp", "前馈力矩 (N·m)", "变量 A 编号", "变量 A 编号"};
        QStringList b = {"", "输出速度 (rad/s)", "Kd", "", "变量 B 编号", "变量 B 编号"};
        legacyHex->setVisible(op == 0);
        legacyALabel->setText(a.value(op));
        legacyBLabel->setText(b.value(op));
        legacyA->setVisible(!a.value(op).isEmpty());
        legacyALabel->setVisible(!a.value(op).isEmpty());
        legacyB->setVisible(!b.value(op).isEmpty());
        legacyBLabel->setVisible(!b.value(op).isEmpty());
    };
    connect(legacyOp, &QComboBox::currentIndexChanged, this, show);
    show(5);
    legacySend = button("发送一次", layout, [this] {
        int op = legacyOp->currentIndex();
        if (op != 5 &&
            !confirm("向节点 " + QString::number(node->value()) + " 发送“" + legacyOp->currentText() + "”？"))
            return;
        send({{"op", "legacy"},
              {"opcode", op},
              {"a", legacyA->value()},
              {"b", legacyB->value()},
              {"hex", legacyHex->text()}});
    });
    auto hint = new QLabel("在连接栏选择“旧协议 · 标准帧”。常用变量编号：0 位置，1 速度，2 Iq，3 Id，4 "
                           "输出力矩，5 母线电压，13 故障，23 运行状态。");
    hint->setWordWrap(true);
    layout->addWidget(hint);
    layout->addStretch();
    return page;
}
QWidget *Window::servicePage() {
    auto page = new QWidget;
    auto l = new QVBoxLayout(page);
    auto common = new QHBoxLayout;
    l->addLayout(common);
    const QList<QPair<QString, QString>> cmds = {{"校准", "action.calibrate"},
                                                 {"设置零位", "action.zero"},
                                                 {"清除故障", "action.clear_fault"},
                                                 {"保存到 Flash", "action.save"},
                                                 {"重启设备", "action.reboot"}};
    for (const auto &[title, path] : cmds) {
        auto b = button(title, common, [this, path] { action(path); });
        b->setProperty("endpoint", path);
    }
    common->addStretch();
    auto files = new QHBoxLayout;
    l->addLayout(files);
    backupBtn = button("备份配置", files, [this] {
        auto path = QFileDialog::getSaveFileName(this, "备份设备配置", "CBA03-config.json", "JSON (*.json)");
        if (!path.isEmpty()) {
            backupPath = path;
            send({{"op", "backup"}});
        }
    });
    restoreBtn = button("从备份恢复到 RAM", files, [this] {
        auto path = QFileDialog::getOpenFileName(this, "打开配置备份", {}, "JSON (*.json)");
        if (path.isEmpty())
            return;
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) {
            log(f.errorString());
            return;
        }
        auto o = QJsonDocument::fromJson(f.readAll()).object();
        if (o["format"] != "CBA03-config-1" || !o["values"].isObject()) {
            log("不支持的备份格式");
            return;
        }
        if (confirm("将备份逐项写入当前设备 RAM 并读回核对？中途失败时已写入的项保留。"))
            send({{"op", "restore"}, {"values", o["values"]}});
    });
    flashBtn = button("应用固件升级", files, [this] { chooseFirmware(); });
    auto rescue = button("连接 Bootloader", files, [this] {
        if (worker.state() == QProcess::NotRunning)
            connectDevice(true);
        else
            log("请先断开当前应用连接");
    });
    rescue->setToolTip("连接已停留在 Bootloader 的单台 CBA03，Classic 500 kbit/s");
    files->addStretch();
    events = new QPlainTextEdit;
    events->setReadOnly(true);
    events->setFont(QFont("Consolas", 10));
    events->setMaximumBlockCount(500);
    l->addWidget(new QLabel("操作记录"));
    l->addWidget(events, 1);
    trace = new QCheckBox("显示 CAN 报文（HEX）");
    l->addWidget(trace);
    raw = new QPlainTextEdit;
    raw->setReadOnly(true);
    raw->setFont(QFont("Consolas", 10));
    raw->setMaximumBlockCount(400);
    l->addWidget(raw, 1);
    connect(trace, &QCheckBox::toggled, this, [this](bool yes) {
        if (ready)
            send({{"op", "trace"}, {"enabled", yes}}, false);
    });
    return page;
}
QString Window::selected() const {
    int i = table->currentRow();
    return i >= 0 && table->item(i, 0) ? table->item(i, 0)->text() : QString();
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
    events->appendPlainText(QTime::currentTime().toString("HH:mm:ss") + "  " + s);
}
void Window::refresh() {
    bool active = worker.state() != QProcess::NotRunning;
    bool fresh = lastSample >= 0 && timer.elapsed() - lastSample < 700;
    bool idle = ready && !busy && !stream && !recovery && !legacy;
    legacySend->setEnabled(ready && legacy && !busy);
    group->setEnabled(!stream && !legacy && modeBox->currentIndex() < 4 && node->value() < 8);
    if (!group->isEnabled() && !stream)
        group->setChecked(false);
    protocolBox->setDisabled(active);
    scan->setEnabled(!active && protocolBox->currentIndex() == 0);
    link->setText(active ? "断开连接" : "连接电机");
    link->setEnabled(!flashing);
    node->setDisabled(active);
    speedBox->setDisabled(active);
    start->setEnabled(idle && fresh && current.value("axis").toInt(-1) == 1 && current["fault"].toInt() == 0);
    apply->setEnabled(ready && stream && !busy && fresh);
    modeBox->setDisabled(stream || busy);
    stop->setEnabled(active && !recovery && !flashing);
    estop->setEnabled(stop->isEnabled() && !legacy);
    auto o = endpoints.value(selected());
    auto type = o["type"].toString(), access = o["access"].toString();
    bool function = type == "function" || type == "void";
    readBtn->setEnabled(idle && !function && access.contains('r'));
    writeBtn->setEnabled(idle && !function && access.contains('w'));
    actBtn->setEnabled(idle && function);
    backupBtn->setEnabled(idle);
    restoreBtn->setEnabled(idle);
    flashBtn->setEnabled(ready && !legacy && !busy && !stream && (recovery || current.value("axis").toInt(-1) == 1));
    for (auto b : findChildren<QPushButton *>())
        if (b->property("endpoint").isValid())
            b->setEnabled(idle && endpoints.contains(b->property("endpoint").toString()));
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
    csvEndpoints.clear();
    for (auto box : signalBox) {
        QSignalBlocker quiet(box);
        while (box->count() > int(std::size(signalsList)))
            box->removeItem(box->count() - 1);
    }
    if (recording.isOpen()) {
        recording.close();
        record->setText("记录 CSV");
    }
    current = {};
    lastSample = -1;
    endpoints.clear();
    rowOf.clear();
    table->setRowCount(0);
    version->clear();
    state->setText("—");
    for (auto card : cards)
        card->setText("—");
    for (auto plot : plots)
        plot->clear();
}
void Window::connectDevice(bool boot, bool scanOnly) {
    fatalReported = false;
    legacy = !boot && protocolBox->currentIndex() == 1;
    clearLive();
    incoming.clear();
    closing = false;
    busy = true;
    ready = false;
    recovery = boot;
    status->setText("正在连接…");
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
    log(scanOnly ? "正在监听节点心跳…" : boot ? "打开引导通道，等待选择固件" : "正在读取实机版本及端点表…");
}
void Window::disconnectDevice() {
    if (worker.state() == QProcess::NotRunning)
        return;
    closing = true;
    stream = false;
    send({{"op", "quit"}}, false);
    worker.closeWriteChannel();
}
void Window::send(QJsonObject c, bool markBusy) {
    if (worker.state() != QProcess::Running)
        return;
    worker.write(QJsonDocument(c).toJson(QJsonDocument::Compact) + "\n");
    if (markBusy) {
        busy = true;
        refresh();
    }
}
void Window::motion(bool update) {
    if (!update && !confirm("使能节点 " + QString::number(node->value()) +
                            "，以面板所填目标开始连续控制？请确认输出轴可安全运动。"))
        return;
    send({{"op", update ? "update" : "start"}, {"mode", modeBox->currentIndex()}, {"values", values()}});
}
void Window::action(QString name) {
    if (!endpoints.contains(name)) {
        log("当前固件没有此动作：" + name);
        return;
    }
    if (confirm("在实际电机上执行 " + name + "？校准、测量与闭环动作可能驱动输出轴。"))
        send({{"op", "action"}, {"name", name}});
}
void Window::chooseFirmware() {
    auto path = QFileDialog::getOpenFileName(this, "选择 CBA03 应用固件", {}, "固件 (*.bin *.hex)");
    if (path.isEmpty())
        return;
    if (!confirm("仅连接一台 CBA03。将擦写应用区、逐字节读回校验并启动新固件。确认使用此镜像？\n" + path))
        return;
    flashing = true;
    send({{"op", "upgrade"}, {"path", path}});
}
void Window::recordToggle() {
    if (recording.isOpen()) {
        recording.close();
        record->setText("记录 CSV");
        csvEndpoints.clear();
        updateWatches();
        return;
    }
    if (!ready || recovery) {
        log("请先连接电机");
        return;
    }
    auto path = QFileDialog::getSaveFileName(this, "保存采样", "CBA03.csv", "CSV (*.csv)");
    if (path.isEmpty())
        return;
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
}
void Window::showEndpoints(QJsonArray list) {
    table->setRowCount(list.size());
    int row = 0;
    for (auto item : list) {
        auto o = item.toObject();
        auto key = o["name"].toString();
        endpoints[key] = o;
        const auto type = o["type"].toString();
        if (key.startsWith("telemetry.") && o["access"].toString().contains('r') && type != "double" &&
            !type.endsWith("64")) {
            QString unit = o["unit"].toString();
            for (auto box : signalBox)
                box->addItem(unit.isEmpty() ? key : key + " (" + unit + ")", key);
        }
        rowOf[key] = row;
        QString range = o.contains("min") || o.contains("max")
                            ? QString("%1 … %2").arg(o["min"].toVariant().toString(), o["max"].toVariant().toString())
                            : "";
        QStringList cols = {key, o["type"].toString(), o["access"].toString(), o["unit"].toString(), range, ""};
        for (int j = 0; j < cols.size(); j++)
            table->setItem(row, j, new QTableWidgetItem(cols[j]));
        table->setRowHidden(row, !key.contains(filter->text(), Qt::CaseInsensitive));
        row++;
    }
}
void Window::handle(QJsonObject o) {
    auto e = o["event"].toString();
    if (e == "rateAttempt" || e == "rateDetected") {
        const int index = speedBox->findData(o["rate"].toInt());
        if (index >= 0) {
            if (e == "rateDetected") {
                speedBox->setCurrentIndex(index);
                log("已确认节点速率：" + speedBox->itemText(index));
            } else {
                status->setText("正在检测速率…");
                notice->setText((o["listen"].toBool() ? QString("正在监听 ") : QString("正在查询 ")) +
                                speedBox->itemText(index));
            }
        }
    } else if (e == "version") {
        unknownMitRange = QVersionNumber::fromString(o["fw"].toString()) > QVersionNumber(1, 0, 6);
        mitRange->setCurrentIndex(0);
        mitRange->setVisible(unknownMitRange && modeBox->currentIndex() == 0);
        version->setText(QString("HW %1     FW %2").arg(o["hw"].toString(), o["fw"].toString()));
    } else if (e == "legacyready") {
        QSettings().setValue("connection/legacyRate", speedBox->currentData());
        ready = true;
        busy = false;
        status->setText("旧协议已连接");
        limitsText->setText("请在“旧协议工具”页发送指令");
        log("收到旧协议变量回包");
        if (trace->isChecked())
            send({{"op", "trace"}, {"enabled", true}}, false);
    } else if (e == "ready") {
        QSettings().setValue("connection/cyberbeastRate", speedBox->currentData());
        showEndpoints(o["endpoints"].toArray());
        ready = true;
        busy = false;
        status->setText("已连接");
        limitsText->setText(QString("减速比 %1   ·   %2")
                                .arg(o["gear"].toDouble())
                                .arg(o["calibrated"] == "true" ? "已校准" : "未校准"));
        log(QString("已读取 %1 个实机端点").arg(endpoints.size()));
        if (trace->isChecked())
            send({{"op", "trace"}, {"enabled", true}}, false);
    } else if (e == "sample") {
        bool first = lastSample < 0;
        const bool refreshControls = first || timer.elapsed() - lastSample >= 700 || o["axis"] != current["axis"] ||
                                     o["fault"] != current["fault"];
        current = o;
        lastSample = timer.elapsed();
        status->setText("在线");
        if (first)
            fields["p"]->setValue(o["pos"].toDouble() * (modeBox->currentIndex() == 1 ? 180.0 / std::numbers::pi : 1));
        for (auto i = cards.begin(); i != cards.end(); ++i)
            i.value()->setText(o[i.key()].isDouble() ? QString::number(o[i.key()].toDouble(), 'f',
                                                                       i.key() == "pos" || i.key() == "iq" ? 3 : 2)
                                                     : QString("—"));
        const double sampleSeconds = o["sampleMs"].toDouble(lastSample) / 1000.;
        for (int i = 0; i < 2; i++)
            if (auto value = o[signalBox[i]->currentData().toString()]; value.isDouble())
                plots[i]->add(sampleSeconds, value.toDouble());
        state->setText(axisName(o["axis"].toInt()) + "   ·   " + faultText(o["fault"].toInt()));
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
        if (!refreshControls)
            return;
    } else if (e == "value") {
        QString key = o["name"].toString();
        if (rowOf.contains(key))
            table->item(rowOf[key], 5)->setText(o["value"].toString());
        log(key + " = " + o["value"].toString());
    } else if (e == "frame") {
        raw->appendPlainText(QTime::currentTime().toString("HH:mm:ss.zzz") + "   " + o["dir"].toString() + "   " +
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
        status->setText("正在通过 Bootloader 升级");
    } else if (e == "bootready") {
        ready = true;
        busy = false;
        status->setText("引导通道已打开");
        log("请选择 CBA03 应用固件");
    } else if (e == "flashed") {
        log("应用区已完成读回校验，已请求启动应用");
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
