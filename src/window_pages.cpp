#include "window.h"
#include "can_rates.h"
#include "telemetry.h"
#include "version.h"

namespace {
QPushButton *button(QString text, QBoxLayout *box, const std::function<void()> &action) {
    auto b = new QPushButton(text);
    box->addWidget(b);
    QObject::connect(b, &QPushButton::clicked, b, action);
    return b;
}

QVBoxLayout *disclosure(QVBoxLayout *layout, const QString &title) {
    auto toggle = new QToolButton;
    toggle->setObjectName(title);
    toggle->setText(title);
    toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    toggle->setCheckable(true);
    toggle->setArrowType(Qt::RightArrow);
    layout->addWidget(toggle, 0, Qt::AlignLeft);
    auto body = new QWidget;
    auto content = new QVBoxLayout(body);
    content->setContentsMargins(12, 0, 0, 4);
    layout->addWidget(body);
    body->hide();
    QObject::connect(toggle, &QToolButton::toggled, body, [toggle, body](bool expanded) {
        toggle->setArrowType(expanded ? Qt::DownArrow : Qt::RightArrow);
        body->setVisible(expanded);
    });
    return content;
}

// Each glyph is drawn in logical coordinates so the rail remains sharp at high DPI.
QIcon navigationIcon(int index) {
    QIcon icon;
    for (auto mode : {QIcon::Normal, QIcon::Selected}) {
        QPixmap image(48, 48);
        image.fill(Qt::transparent);
        QPainter p(&image);
        p.setRenderHint(QPainter::Antialiasing);
        p.scale(2, 2);
        p.setPen(QPen(mode == QIcon::Selected ? QColor("#b0efda") : QColor("#b3c9ca"), 1.7, Qt::SolidLine, Qt::RoundCap,
                      Qt::RoundJoin));
        if (index == 0) {
            p.drawPolyline(QPolygonF{{2, 13}, {6, 13}, {9, 5}, {13, 19}, {16, 11}, {22, 11}});
        } else if (index == 1) {
            for (int y : {6, 12, 18}) {
                int x = y == 12 ? 8 : 16;
                p.drawLine(3, y, x - 3, y);
                p.drawEllipse(QPointF(x, y), 2.5, 2.5);
                p.drawLine(x + 3, y, 21, y);
            }
        } else if (index == 2) {
            p.drawRoundedRect(QRectF(2.5, 4.5, 19, 15), 2, 2);
            p.drawPolyline(QPolygonF{{6, 9}, {9, 12}, {6, 15}});
            p.drawLine(12, 15, 17, 15);
        } else {
            p.drawEllipse(QPointF(12, 12), 6.5, 6.5);
            p.drawEllipse(QPointF(12, 12), 2.5, 2.5);
            for (int i = 0; i < 8; ++i) {
                p.save();
                p.translate(12, 12);
                p.rotate(i * 45);
                p.drawLine(0, -7, 0, -9);
                p.restore();
            }
        }
        p.end();
        image.setDevicePixelRatio(2);
        icon.addPixmap(image, mode);
    }
    return icon;
}
} // namespace

void Window::buildWorkspace() {
    setWindowTitle("CBA03 Studio · 关节工作台");
    resize(1210, 820);
    auto root = new QWidget;
    root->setObjectName("page");
    setCentralWidget(root);
    auto shell = new QHBoxLayout(root);
    shell->setContentsMargins(0, 0, 0, 0);
    shell->setSpacing(0);

    auto rail = new QWidget;
    rail->setObjectName("rail");
    rail->setFixedWidth(150);
    shell->addWidget(rail);
    auto railLayout = new QVBoxLayout(rail);
    railLayout->setContentsMargins(10, 20, 10, 16);
    auto brand = new QLabel("CBA03 Studio");
    brand->setObjectName("brand");
    brand->setAlignment(Qt::AlignCenter);
    railLayout->addWidget(brand);
    railLayout->addSpacing(20);
    auto navigation = new QListWidget;
    navigation->setAccessibleName("工作区导航");
    navigation->setObjectName("navigation");
    navigation->setIconSize(QSize(20, 20));
    navigation->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    railLayout->addWidget(navigation, 1);
    auto release = new QLabel("v" STUDIO_VERSION);
    release->setContentsMargins(10, 0, 0, 0);
    release->setObjectName("railVersion");
    railLayout->addWidget(release);

    auto workspace = new QVBoxLayout;
    workspace->setContentsMargins(16, 14, 16, 8);
    workspace->setSpacing(10);
    shell->addLayout(workspace, 1);
    auto actions = new QHBoxLayout;
    workspace->addLayout(actions);
    auto heading = new QLabel;
    heading->setObjectName("heading");
    actions->addWidget(heading);
    actions->addStretch();
    state = new QLabel;
    state->setObjectName("muted");
    actions->addWidget(state);
    status = new QLabel("未连接");
    status->setObjectName("status");
    actions->addWidget(status);
    actions->addSpacing(6);
    stop = button("停止 · F6", actions, [this] {
        stream = false;
        send({{"op", "stop"}});
    });
    stop->setShortcut(QKeySequence("F6"));
    estop = button("总线急停 · F12", actions, [this] {
        stream = false;
        send({{"op", "estop"}});
    });
    estop->setObjectName("estop");
    estop->setShortcut(QKeySequence("F12"));

    auto toolbar = new QFrame;
    toolbar->setObjectName("toolbar");
    auto connection = new QHBoxLayout(toolbar);
    connection->setContentsMargins(12, 7, 12, 7);
    workspace->addWidget(toolbar);
    connection->addWidget(new QLabel("节点"));
    node = new QSpinBox;
    node->setAccessibleName("节点");
    node->setRange(1, 127);
    connection->addWidget(node);
    speedBox = new QComboBox;
    speedBox->setAccessibleName("CAN 速率");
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
    link->setObjectName("primary");
    link->setToolTip("连接前请在 DMTool 中关闭设备");

    connection->addStretch();
    version = new QLabel;
    version->setObjectName("muted");
    connection->addWidget(version);
    auto stack = new QStackedWidget;
    workspace->addWidget(stack, 1);
    auto addPage = [&](QString name, QWidget *page) {
        auto scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setWidget(page);
        int index = stack->addWidget(scroll);
        auto item = new QListWidgetItem(navigationIcon(index), name, navigation);
        item->setSizeHint(QSize(0, 40));
    };
    addPage("实时工作台", monitorPage());
    addPage("设备参数", parameterPage());
    addPage("设备维护", servicePage());
    addPage("设置", settingsPage());
    connect(navigation, &QListWidget::currentRowChanged, stack, [=](int row) {
        stack->setCurrentIndex(row);
        heading->setText(navigation->item(row)->text());
    });
    navigation->setCurrentRow(0);
    notice = new QLabel;
    notice->setObjectName("notice");
    notice->setWordWrap(true);
    notice->hide();
    workspace->addWidget(notice);
}
QWidget *Window::settingsPage() {
    auto page = new QWidget;
    auto layout = new QVBoxLayout(page);
    auto updates = new QGroupBox("软件更新");
    auto u = new QVBoxLayout(updates);
    u->addWidget(new QLabel("CBA03 Studio   v" STUDIO_VERSION "   ·   Windows x64"));
    autoUpdate = new QCheckBox("自动检查并安装稳定版更新");
    autoUpdate->setChecked(!STUDIO_GS_USB && QSettings().value("updates/automatic", true).toBool());
    u->addWidget(autoUpdate);
    if (STUDIO_GS_USB)
        autoUpdate->hide();
    auto stateRow = new QHBoxLayout;
    if (STUDIO_GS_USB)
        button("查看 gs_usb 构建", stateRow, [] {
            QDesktopServices::openUrl(QUrl("https://github.com/" STUDIO_REPOSITORY "/actions/workflows/windows.yml"));
        });
    else
        button("检查并更新", stateRow, [this] { updater.check(); });
    updateStatus =
        new QLabel(STUDIO_GS_USB ? "gs_usb 实验版请从 Actions 下载同渠道安装包或便携版。" : "电机连接期间会推迟安装。");
    updateStatus->setWordWrap(true);
    stateRow->addWidget(updateStatus, 1);
    u->addLayout(stateRow);
    layout->addWidget(updates);
    updater.report = [this](QString message) {
        updateStatus->setText(message);
        if (updater.pending() && !uiClock.isActive())
            uiClock.start();
    };
    connect(autoUpdate, &QCheckBox::toggled, this, [this](bool enabled) {
        QSettings().setValue("updates/automatic", enabled);
        if (enabled)
            updater.check();
        else {
            updater.cancel();
            updateStatus->setText("已关闭自动更新");
        }
    });
    auto advanced = disclosure(layout, "CAN 协议与兼容");
    auto protocol = new QFormLayout;
    protocol->setFieldGrowthPolicy(QFormLayout::FieldsStayAtSizeHint);
    protocolBox = new QComboBox;
    protocolBox->setAccessibleName("CAN 协议");
    protocolBox->addItems({"CyberBeast · 扩展帧", "旧协议 · 标准帧"});
    protocol->addRow("连接协议", protocolBox);
    advanced->addLayout(protocol);
    group = new QCheckBox("按节点位掩码广播");
    group->setToolTip("只选择当前节点，支持节点 1–7 的 MIT、位置、速度和力矩模式");
    advanced->addWidget(group);
    connect(group, &QCheckBox::toggled, this,
            [this](bool checked) { start->setText(checked ? "使能并开始广播" : "使能并开始控制"); });
    auto commands = legacyCommands();
    advanced->addWidget(commands);
    commands->hide();
    connect(protocolBox, &QComboBox::currentIndexChanged, commands, [this, commands](int index) {
        group->setVisible(index == 0);
        commands->setVisible(index == 1);
    });
    auto project = disclosure(layout, "关于项目");
    auto links = new QHBoxLayout;
    project->addLayout(links);
    button("作者主页", links, [] { QDesktopServices::openUrl(QUrl("https://github.com/ZhangStudyLife")); });
    button("GitHub 仓库", links, [] { QDesktopServices::openUrl(QUrl("https://github.com/" STUDIO_REPOSITORY)); });
    links->addStretch();
    layout->addStretch();
    page->layout()->setContentsMargins(0, 0, 0, 0);
    return page;
}
QWidget *Window::monitorPage() {
    auto page = new QWidget;
    auto row = new QHBoxLayout(page);
    row->setSpacing(12);
    auto left = new QVBoxLayout;
    left->setSpacing(10);
    row->addLayout(left, 3);
    auto tiles = new QGridLayout;
    left->addLayout(tiles);
    int n = 0;
    for (int idx : {0, 1, 2, 4, 6, 7}) {
        auto s = signalsList[idx];
        auto box = new QFrame;
        box->setObjectName("metric");
        auto l = new QVBoxLayout(box);
        l->setContentsMargins(12, 6, 12, 6);
        l->setSpacing(0);
        auto label = new QLabel(QString("%1   %2").arg(s.name, s.unit));
        label->setObjectName("metricLabel");
        l->addWidget(label);
        auto val = new QLabel("—");
        val->setObjectName("metricValue");
        l->addWidget(val);
        cards[s.key] = val;
        tiles->addWidget(box, n / 3, n % 3);
        n++;
    }
    for (int i = 0; i < 2; i++) {
        auto chart = new QFrame;
        chart->setObjectName("chart");
        auto layout = new QVBoxLayout(chart);
        layout->setContentsMargins(10, 8, 10, 4);
        layout->setSpacing(1);
        left->addWidget(chart, 1);
        auto bar = new QHBoxLayout;
        layout->addLayout(bar);
        auto key = new QFrame;
        key->setFixedSize(4, 18);
        key->setStyleSheet(i == 0 ? "background:#087c69;border-radius:2px;" : "background:#3473a9;border-radius:2px;");
        bar->addWidget(key);
        auto box = new QComboBox;
        box->setAccessibleName(QString("曲线 %1 信号").arg(i + 1));
        if (i == 0) {
            for (const auto &s : signalsList)
                box->addItem(QString("%1 (%2)").arg(s.name, s.unit), s.key);
        } else {
            box->setModel(signalBox[0]->model());
        }
        signalBox[i] = box;
        box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        box->setMinimumContentsLength(16);
        box->setCurrentIndex(defaultPlotSignals[i]);
        bar->addWidget(box);
        bar->addStretch();
        if (!i)
            record = button("记录 CSV", bar, [this] { recordToggle(); });
        plots[i] = new Plot(i == 0 ? QColor("#087c69") : QColor("#3473a9"));
        layout->addWidget(plots[i], 1);
        connect(box, &QComboBox::currentIndexChanged, this, [this, i] {
            plots[i]->clear();
            updateWatches();
        });
    }
    auto panel = new QGroupBox("单关节控制");
    panel->setMinimumWidth(285);
    auto form = new QVBoxLayout(panel);
    row->addWidget(panel, 1);

    modeBox = new QComboBox;
    modeBox->setAccessibleName("控制模式");
    modeBox->addItems({"MIT 力位混合", "位置 CSP", "速度 CSV", "输出轴力矩", "电机 q 轴电流"});
    form->addWidget(modeBox);
    auto grid = new QGridLayout;
    grid->setColumnStretch(1, 1);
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
        grid->addWidget(lab, k, 0);
        grid->addWidget(box, k, 1);
    }
    auto showMode = [this, previousMode = 0, mitVelocity = 0.0, csvVelocity = 0.0]() mutable {
        // Both commands use "v", but MIT takes rad/s and CSV takes rpm.
        auto velocity = fields["v"];
        if (previousMode == 0)
            mitVelocity = velocity->value();
        if (previousMode == 2)
            csvVelocity = velocity->value();
        const int m = modeBox->currentIndex();
        previousMode = m;
        QStringList keys;
        switch (m) {
        case 0:
            keys = {"p", "v", "kp", "kd", "tau"};
            velocity->setValue(mitVelocity);
            break;
        case 1:
            keys = {"p", "rpm", "i"};
            break;
        case 2:
            keys = {"v", "i"};
            velocity->setValue(csvVelocity);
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
        if (m <= 1) {
            positionInitialized = false;
            copyPosition();
            if (!positionInitialized)
                fields["p"]->setValue(0);
        }
    };
    mitRange = new QComboBox;
    mitRange->addItem("选择此固件构建的 MIT 位置量程", 0);
    mitRange->addItem("旧构建 ±1 rad", 1.0);
    mitRange->addItem("新版 ±12.5 rad", 12.5);
    mitRange->setVisible(false);
    form->addWidget(mitRange);
    connect(modeBox, &QComboBox::currentIndexChanged, this,
            [this] { mitRange->setVisible(modeBox->currentIndex() == 0 && unknownMitRange); });
    showMode();
    connect(modeBox, &QComboBox::currentIndexChanged, this, showMode);
    usePosition = button("使用当前位置", form, [this] { copyPosition(); });
    form->addSpacing(10);
    start = button("使能并开始控制", form, [this] { motion(false); });
    start->setObjectName("primary");
    apply = button("更新目标", form, [this] { motion(true); });
    limitsText = new QLabel;
    limitsText->setObjectName("muted");
    limitsText->setWordWrap(true);
    form->addWidget(limitsText);
    form->addStretch();
    page->layout()->setContentsMargins(0, 0, 0, 0);
    return page;
}
QWidget *Window::parameterPage() {
    auto page = new QWidget;
    auto l = new QVBoxLayout(page);
    filter = new QLineEdit;
    filter->setPlaceholderText("筛选端点名称");
    filter->setClearButtonEnabled(true);
    l->addWidget(filter);
    table = new QTableView;
    endpointModel = new EndpointModel(table);
    auto filtered = new QSortFilterProxyModel(table);
    filtered->setSourceModel(endpointModel);
    filtered->setFilterCaseSensitivity(Qt::CaseInsensitive);
    table->setModel(filtered);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setAlternatingRowColors(true);
    table->setShowGrid(false);
    // Measure the visible rows on readback, not the entire descriptor.
    table->horizontalHeader()->setResizeContentsPrecision(0);
    for (int column = 1; column < EndpointModel::ColumnCount; ++column)
        table->horizontalHeader()->setSectionResizeMode(column, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    table->horizontalHeader()->setMinimumSectionSize(68);
    table->verticalHeader()->hide();
    l->addWidget(table, 1);
    connect(filter, &QLineEdit::textChanged, this, [this, filtered](const QString &v) {
        const auto previous = selected();
        filtered->setFilterFixedString(v);
        if (selected() != previous)
            table->setCurrentIndex({});
        refresh();
    });
    connect(table->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] {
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
    page->layout()->setContentsMargins(0, 0, 0, 0);
    return page;
}
QWidget *Window::legacyCommands() {
    auto panel = new QGroupBox("标准帧指令");
    panel->setMaximumWidth(620);
    auto content = new QVBoxLayout(panel);
    auto form = new QFormLayout;
    content->addLayout(form);
    legacyOp = new QComboBox;
    legacyOp->addItems({"MIT 打包指令（8 字节）", "位置与速度", "位置与速度增益", "前馈力矩", "设置回包变量",
                        "读取变量", "进入电机模式", "返回空闲", "设置零位"});
    legacyOp->setCurrentIndex(5);
    form->addRow("指令", legacyOp);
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
    auto variables = new QLabel("变量编号：0 位置，1 速度，2 Iq，3 Id，4 输出力矩，5 母线电压，13 故障，23 运行状态。");
    variables->setWordWrap(true);
    variables->setObjectName("muted");
    content->addWidget(variables);
    auto show = [this, variables](int op) {
        QStringList a = {"", "输出位置 (rad)", "Kp", "前馈力矩 (N·m)", "变量 A 编号", "变量 A 编号"};
        QStringList b = {"", "输出速度 (rad/s)", "Kd", "", "变量 B 编号", "变量 B 编号"};
        legacyHex->setVisible(op == 0);
        legacyALabel->setText(a.value(op));
        legacyBLabel->setText(b.value(op));
        legacyA->setVisible(!a.value(op).isEmpty());
        legacyALabel->setVisible(!a.value(op).isEmpty());
        legacyB->setVisible(!b.value(op).isEmpty());
        legacyBLabel->setVisible(!b.value(op).isEmpty());
        variables->setVisible(op == 4 || op == 5);
    };
    connect(legacyOp, &QComboBox::currentIndexChanged, this, show);
    show(5);
    legacySend = button("发送一次", content, [this] {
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
    return panel;
}
QWidget *Window::servicePage() {
    auto page = new QWidget;
    auto l = new QVBoxLayout(page);
    auto actions = new QGroupBox("设备操作");
    auto common = new QHBoxLayout(actions);
    l->addWidget(actions);
    const QList<QPair<QString, QString>> cmds = {{"校准", "action.calibrate"},
                                                 {"设置零位", "action.zero"},
                                                 {"清除故障", "action.clear_fault"},
                                                 {"保存到 Flash", "action.save"}};
    for (const auto &[title, path] : cmds) {
        endpointActions[path] = button(title, common, [this, path] { action(path); });
    }
    common->addStretch();
    auto maintenance = new QGroupBox("配置与固件");
    auto files = new QHBoxLayout(maintenance);
    l->addWidget(maintenance);
    backupBtn = button("备份配置", files, [this] {
        auto path = QFileDialog::getSaveFileName(this, "备份设备配置", "CBA03-config.json", "JSON (*.json)");
        if (!path.isEmpty()) {
            backupPath = path;
            send({{"op", "backup"}});
        }
    });
    flashBtn = button("应用固件升级", files, [this] { chooseFirmware(); });
    flashBtn->setToolTip("适用于 CBA03 4.2.89。电机空闲、无故障并结束 CSV 记录，或连接 Bootloader 后可用。");
    files->addStretch();
    firmwarePanel = new FirmwarePanel;
    l->addWidget(firmwarePanel);
    auto advanced = disclosure(l, "高级维护与诊断");
    auto tools = new QHBoxLayout;
    advanced->addLayout(tools);
    restoreBtn = button("从备份恢复到 RAM", tools, [this] {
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
    endpointActions["action.reboot"] = button("重启设备", tools, [this] { action("action.reboot"); });
    auto rescue = button("连接 Bootloader", tools, [this] {
        if (worker.state() == QProcess::NotRunning)
            connectDevice(true);
        else
            log("请先断开当前应用连接");
    });
    rescue->setToolTip("连接已停留在 Bootloader 的单台 CBA03，Classic 500 kbit/s");
    tools->addStretch();
    events = new QPlainTextEdit;
    events->setReadOnly(true);
    events->setFont(QFont("Consolas", 10));
    events->setMaximumBlockCount(500);
    advanced->addWidget(new QLabel("操作记录"));
    advanced->addWidget(events);
    trace = new QCheckBox("显示 CAN 报文（HEX）");
    advanced->addWidget(trace);
    raw = new QPlainTextEdit;
    raw->setReadOnly(true);
    raw->hide();
    raw->setFont(QFont("Consolas", 10));
    raw->setMaximumBlockCount(400);
    advanced->addWidget(raw);
    connect(trace, &QCheckBox::toggled, raw, &QWidget::setVisible);
    connect(trace, &QCheckBox::toggled, this, [this](bool yes) {
        if (ready)
            send({{"op", "trace"}, {"enabled", yes}}, false);
    });
    l->addStretch();
    page->layout()->setContentsMargins(0, 0, 0, 0);
    return page;
}
