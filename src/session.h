#pragma once
#include "buffered_channel.h"
#include <array>

struct DeviceChanged : std::runtime_error {
    DeviceChanged() : std::runtime_error("设备版本或序列号已变化，请重新连接并核对目标设备") {}
};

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
    bool driveHealthy(Clock::time_point now) const;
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
    QByteArray deviceInfo;
    struct Reply {
        Clock::time_point receivedAt{};
        bool fresh = false;
    };
    std::array<Reply, 0x47 - 0x41 + 1> received{};
    struct Watch {
        QString name, type;
        QByteArray request;
        bool fresh = false;
    };
    QMap<int, Watch> watches;
    int queryIndex = 0, mode = 0;
    double activeMitRange = 0;
    QByteArray target;
    bool trace = false, group = false;
    void setWatches(QJsonArray names);
    void publishSample(Clock::time_point now);
    void traceFrame(const Frame &frame, const char *direction);
    bool isHeartbeat(const Frame &frame) const;
    bool heartbeatFresh(Clock::time_point now) const;
    bool controlFeedbackValid(int selected) const;
    void observeQuery(const Frame &frame);
    QByteArray legacyRequest(int op, QByteArray bytes, bool reply);
    void legacyCommand(const QJsonObject &command);
    void sample();
    void start(int selected, const QJsonObject &values);
};
