#pragma once
#include "plot.h"
#include "link_ipc.h"
#include "updater.h"
#include "firmware_panel.h"
#include <QtWidgets>
#include <array>

class EndpointModel final : public QAbstractTableModel {
  public:
    using QAbstractTableModel::QAbstractTableModel;
    enum Column { Name, Type, Access, Unit, Range, Value, ColumnCount };
    using Row = std::array<QString, ColumnCount>;
    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : int(rows.size()); }
    int columnCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : ColumnCount; }
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    void replace(QList<Row> data);
    int rowFor(const QString &name) const { return rowOf.value(name, -1); }
    void setValue(const QString &name, const QString &value);

  private:
    QList<Row> rows;
    QHash<QString, int> rowOf;
};

class Window : public QMainWindow {
  public:
    explicit Window(bool selfTest);

  protected:
    void closeEvent(QCloseEvent *) override;

  private:
    friend class WindowTest;
    void buildWorkspace();
    void setStatus(const QString &text, const QString &tone = {});
    StudioUpdater updater{this};
    QCheckBox *autoUpdate;
    QLabel *updateStatus;
    QWidget *settingsPage();
    LinkProcess worker;
    QTimer pulse, uiClock, traceTimer;
    QElapsedTimer timer;
    bool fatalReported = false, unknownMitRange = false, legacy = false;
    QComboBox *protocolBox, *legacyOp;
    QDoubleSpinBox *legacyA, *legacyB;
    QLineEdit *legacyHex;
    QPushButton *legacySend;
    QLabel *legacyALabel, *legacyBLabel;
    QCheckBox *group;
    QWidget *legacyCommands();
    QComboBox *mitRange, *speedBox, *modeBox, *signalBox[2];
    QSpinBox *node;
    QPushButton *scan, *link, *start, *usePosition, *apply, *stop, *estop;
    QLabel *status, *version, *state, *notice, *limitsText;
    QMap<QString, QLabel *> cards;
    QMap<QString, QDoubleSpinBox *> fields;
    QMap<QString, QLabel *> labels;
    Plot *plots[2];
    QTableView *table;
    EndpointModel *endpointModel;
    QLineEdit *filter, *edit;
    QPlainTextEdit *raw, *events;
    QStringList pendingTrace;
    QCheckBox *trace;
    QPushButton *readBtn, *writeBtn, *actBtn, *backupBtn, *restoreBtn, *flashBtn;
    QHash<QString, QPushButton *> endpointActions;
    bool ready = false, busy = false, stream = false, recovery = false, closing = false, flashing = false;
    bool positionInitialized = false;
    qint64 lastSample = -1;
    QJsonObject current;
    QString backupPath;
    QString hardwareVersion, firmwareVersion;
    FirmwarePanel *firmwarePanel;
    QStringList csvEndpoints;
    QStringList plotEndpoints() const;
    void updateWatches();
    QFile recording;
    QPointer<QFileDialog> recordDialog;
    QPushButton *record;
    void connectDevice(bool boot = false, bool scanOnly = false);
    void disconnectDevice();
    void handle(const QJsonObject &);
    void send(QJsonObject cmd, bool markBusy = true);
    void log(QString);
    void flushTrace();
    void refresh();
    void clearLive();
    void copyPosition();
    void motion(bool update);
    void action(QString name);
    void showEndpoints(const QJsonArray &);
    void recordToggle();
    void startRecording(const QString &path);
    void recordSample(const QJsonObject &sample);
    void stopRecording(QString error = {});
    bool confirm(QString message);
    QWidget *monitorPage();
    QWidget *parameterPage();
    QWidget *servicePage();
    QString selected() const;
    QJsonObject values() const;
    bool canFlash() const;
    void chooseFirmware();
    void restoreConfiguration(const QString &path);
};
