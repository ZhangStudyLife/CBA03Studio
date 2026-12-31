#pragma once
#include <QGroupBox>
#include <QJsonObject>
#include <QProcess>
#include <QTimer>
#include <functional>

class QCheckBox;
class QLabel;
class QPushButton;

class FirmwarePanel final : public QGroupBox {
  public:
    explicit FirmwarePanel(QWidget *parent = nullptr);
    ~FirmwarePanel() override;
    void checkAtStartup();
    std::function<void(QString)> notify;
    void setDevice(const QString &hardware, const QString &version);
    bool active() const { return job.state() != QProcess::NotRunning; }
    QString suggestedPath() const;
    QString expectedDigest(const QString &path) const;
    QString buildDescription(const QString &path) const;

  private:
    friend class WindowTest;
    QPushButton *check, *compile;
    QCheckBox *watch;
    QLabel *summary;
    QProcess job;
    QTimer limit;
    QJsonObject source, lastBuild;
    QString deviceHardware, deviceVersion, output;
    bool revisionChanged = false;
    void acceptSource(const QJsonObject &result);
    void run(const QString &target = {});
    void finish(int exitCode);
    void refresh();
};
