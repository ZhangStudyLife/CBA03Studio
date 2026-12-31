#include "adapter_channel.h"
#include "can_stream.h"
#include "link_ipc.h"
#include "session.h"
#include "can_rates.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <iostream>
#include <mutex>
#include <thread>
#include <utility>
#include <windows.h>
#include <timeapi.h>
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
namespace {
std::mutex inputMutex;
std::condition_variable inputReady;
constexpr size_t maxPendingCommands = 64;
std::deque<QJsonObject> input;
QString inputError;
std::atomic_bool ended = false, interruptWait = false;
void output(QString event, QJsonObject o = {}) {
    if (event == "sample")
        o["sampleMs"] = std::chrono::duration<double, std::milli>(Clock::now().time_since_epoch()).count();
    const auto line = eventLine(event, std::move(o));
    std::cout.write(line.constData(), line.size()).flush();
}
void readCommands() {
    QString failure;
    try {
        for (;;) {
            auto cmd = readLinkMessage(std::cin);
            const auto op = cmd.value("op");
            if (cmd.isEmpty() || op == "quit")
                break;
            require(op.isString(), "通信指令缺少操作名");
            if (op == "pulse")
                cmd["receipt"] = double(
                    std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count());
            std::lock_guard guard(inputMutex);
            if (op == "stop" || op == "estop") {
                interruptWait = true;
                // A later node stop must not downgrade a pending bus emergency stop.
                if (!input.empty() && input.front()["op"] == "estop")
                    input.resize(1);
                else {
                    input.clear();
                    input.push_front(std::move(cmd));
                }
            } else {
                if ((op == "pulse" || op == "watch" || op == "trace") && !input.empty() && input.back()["op"] == op)
                    input.pop_back();
                require(input.size() < maxPendingCommands, "通信指令积压，已断开连接");
                input.push_back(std::move(cmd));
            }
            inputReady.notify_one();
        }
    } catch (const std::exception &e) {
        failure = QString::fromUtf8(e.what());
    }
    std::lock_guard guard(inputMutex);
    inputError = failure;
    ended = true;
    inputReady.notify_one();
}
} // namespace
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    std::cin.tie(nullptr);
    auto args = app.arguments();
    if (args.size() == 4 && args[1] == "--can-stream")
        return runCanStream(args[2].toInt(), args[3].toInt());
    if (args.size() < 5)
        return 2;
    const bool autoLegacy = args[4] == "auto-legacy";
    const bool automatic = autoLegacy || args[4] == "auto-app";
    if (args.size() != 5 && !(automatic && args.size() == 6))
        return 2;
    int node = args[1].toInt(), arb = args[2].toInt(), data = args[3].toInt();
    if (node < 1 || node > 127 || arb <= 0 || data < 0)
        return 2;
    const auto rates = connectionRates(data ? data : arb, args.value(5).toInt(), autoLegacy);
    if (automatic) {
        data = rates.first() > 1000000 ? rates.first() : 0;
        arb = data ? 1000000 : rates.first();
    }
    bool recovery = args[4] == "boot";
    auto bus = makeAdapter([] { return ended || interruptWait; });
    Session session(*bus, node, data > 0, ended, interruptWait, output);
    int rc = 0;
    QString fatal;
    bool connected = false;
    std::thread(readCommands).detach();
    try {
        int activeRate = bus->open(arb, data, args[4] == "auto-app", args.value(5).toInt());
        if (automatic) {
            auto found = detectRate(session.proto, rates, activeRate, autoLegacy, [&](int rate, bool listen) {
                require(!ended && !interruptWait, "操作已中断");
                output("rateAttempt", {{"rate", rate}, {"listen", listen}});
            });
            data = found.rate > 1000000 ? found.rate : 0;
            arb = data ? 1000000 : found.rate;
            output("rateDetected", {{"rate", found.rate}});
            if (autoLegacy) {
                session.legacy = true;
                session.legacyPoll();
                output("legacyready");
            } else {
                session.connectMotor(found.reply);
            }
            bus->retainSpeed();
        } else if (args[4] == "scan") {
            QSet<int> nodes;
            bus->observe = [&](const Frame &f) {
                auto id = int((f.id >> 2) & 255);
                if (f.ext && ((f.id >> 18) & 255) == 0x48 && f.data.size() >= 8 && id > 0 && id < 128)
                    nodes.insert(id);
            };
            auto until = Clock::now() + 1500ms;
            while (Clock::now() < until && !ended && !interruptWait) {
                bus->pump(true);
                std::this_thread::sleep_for(10ms);
            }
            auto sorted = nodes.values();
            std::sort(sorted.begin(), sorted.end());
            QJsonArray ids;
            for (int id : sorted)
                ids.append(id);
            output("nodes", {{"ids", ids}});
            ended = true;
        } else if (recovery) {
            session.boot = true;
            output("bootready");
        } else if (args[4] == "legacy") {
            require(data == 0, "旧协议需要 Classic CAN");
            session.legacy = true;
            session.legacyPoll();
            output("legacyready");
        } else
            session.connectMotor();
        connected = !session.boot && args[4] != "scan";
        // Windows can round short timed waits to ~16 ms at the default clock resolution.
        const bool fineTimer = !session.boot && timeBeginPeriod(1) == TIMERR_NOERROR;
        auto restoreTimer = qScopeGuard([&] {
            if (fineTimer)
                timeEndPeriod(1);
        });
        auto sampleAt = Clock::now(), driveAt = Clock::now();
        int failures = 0;
        while (!ended) {
            QJsonObject c;
            {
                std::unique_lock g(inputMutex);
                if (input.empty() && !ended) {
                    auto wake = session.boot ? Clock::time_point::max() : sampleAt;
                    if (session.driving)
                        wake = std::min(wake, driveAt);
                    auto hasCommand = [] { return ended || !input.empty(); };
                    if (wake == Clock::time_point::max())
                        inputReady.wait(g, hasCommand);
                    else
                        inputReady.wait_until(g, wake, hasCommand);
                }
                if (ended)
                    break;
                if (!input.empty()) {
                    c = input.front();
                    input.pop_front();
                    interruptWait = false;
                }
            }
            if (!c.isEmpty()) {
                try {
                    session.runCommand(c);
                    if (c["op"] != "pulse") {
                        if (c["op"] != "watch" && c["op"] != "trace" && c["op"] != "update")
                            session.pollStart = {};
                        if (c["op"] == "start")
                            driveAt = Clock::now() + 10ms;
                        output("done", {{"op", c["op"]}});
                    }
                } catch (const std::exception &e) {
                    if (interruptWait || ended)
                        continue;
                    if (session.ownsMotor)
                        session.stop();
                    output("error", {{"text", QString::fromUtf8(e.what())}});
                }
            }
            auto now = Clock::now();
            if (!interruptWait && !ended && session.driving && now >= driveAt) {
                // At low bitrates the next telemetry round may be hundreds of milliseconds away.
                try {
                    bus->pump();
                } catch (const std::exception &e) {
                    if (!interruptWait && !ended) {
                        session.stop();
                        output("error", {{"text", QString::fromUtf8(e.what())}});
                    }
                    continue;
                }
                now = Clock::now();
                if (interruptWait || ended)
                    continue;
                if (!session.driveHealthy(now)) {
                    session.stop();
                    output("error", {{"text", "控制已停：界面、心跳或驱动状态异常"}});
                } else
                    session.sendTarget();
                driveAt = now + 10ms;
            }
            if (!session.boot && now >= sampleAt && !interruptWait && !ended) {
                try {
                    if (session.legacy)
                        session.legacyPoll();
                    else
                        session.poll();
                    failures = 0;
                } catch (const std::exception &e) {
                    if (interruptWait || ended)
                        continue;
                    const bool stopped = session.ownsMotor;
                    if (stopped)
                        session.stop();
                    if (++failures >= 3)
                        throw;
                    output(stopped ? "error" : "warning", {{"text", QString::fromUtf8(e.what())}});
                }
                if (session.legacy) {
                    sampleAt = Clock::now() + 30ms;
                } else {
                    const auto interval = session.pollInterval(arb);
                    sampleAt += interval;
                    if (sampleAt <= now)
                        sampleAt = now + interval;
                }
            }
        }
    } catch (const std::exception &e) {
        fatal = QString::fromUtf8(e.what());
        rc = 1;
    }
    // quit/EOF can overtake a queued stop before the main loop has dispatched it.
    bool pendingStop, emergency;
    {
        std::lock_guard guard(inputMutex);
        pendingStop = interruptWait;
        emergency = pendingStop && !input.empty() && input.front()["op"] == "estop";
        if (!inputError.isEmpty()) {
            fatal = inputError;
            rc = 1;
        }
    }
    if (session.ownsMotor || (connected && pendingStop)) {
        try {
            session.stop(emergency);
        } catch (const std::exception &e) {
            fatal = QString::fromUtf8(e.what());
            rc = 1;
        }
    }
    if (rc)
        output("fatal", {{"text", fatal}});
    // Bound the vendor SDK teardown, which can block after unplugging the USB device.
    std::thread([rc] {
        std::this_thread::sleep_for(1800ms);
        std::_Exit(rc);
    }).detach();
    bus->shutdown();
    std::_Exit(rc);
}
