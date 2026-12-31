#pragma once
#include "buffered_channel.h"

class Session {
  public:
    using Clock = std::chrono::steady_clock;
    using Publish = std::function<void(QString, QJsonObject)>;
    Session(BufferedChannel &bus, int node, bool fd, std::atomic_bool &exitFlag, const std::atomic_bool &cancelFlag,
            Publish publish);
    Protocol proto;
    Clock::time_point pollStart{}, heartbeat{}, lastDrive{};
    int axis = -1, faultSummary = -1;
    bool driving = false, ownsMotor = false, boot = false, legacy = false;
    void connectMotor(QByteArray versionReply = {});
    void poll();
    void legacyPoll();
    std::chrono::microseconds pollInterval(int bitrate) const;
    void runCommand(QJsonObject command);
    void sendTarget();
    void stop(bool emergency = false);

  private:
    BufferedChannel &bus;
    std::atomic_bool &ended;
    const std::atomic_bool &interruptWait;
    Publish output;
    QJsonObject latest;
    QString hardware;
    QMap<int, Clock::time_point> received;
    Clock::time_point publishedAt{};
    QMap<int, QString> watches;
    int queryIndex = 0, mode = 0;
    QByteArray target;
    bool trace = false, group = false;
    void setWatches(QJsonArray names);
    void observeQuery(const Frame &frame);
    QByteArray legacyRequest(int op, QByteArray bytes, bool reply);
    void legacyCommand(const QJsonObject &command);
    void sample();
    void start(int selected, const QJsonObject &values);
};
