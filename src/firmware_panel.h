#pragma once
#include <QGroupBox>
#include <QJsonObject>
#include <QProcess>
#include <QTimer>

class QLabel;
class QPushButton;

class FirmwarePanel final : public QGroupBox {
  public:
    explicit FirmwarePanel(QWidget *parent = nullptr);
    void setDevice(const QString &hardware, const QString &version);
    bool active() const { return job.state() != QProcess::NotRunning; }
    QString suggestedPath() const { return builtPath; }
    QString expectedDigest(const QString &path) const;

  private:
    friend class WindowTest;
    QPushButton *check, *compile;
    QLabel *summary;
    QProcess job;
    QTimer limit;
    QJsonObject source;
    QString deviceHardware, deviceVersion, output, builtPath, digest;
    void run(const QString &target = {});
    void finish(int exitCode);
    void refresh();
};
