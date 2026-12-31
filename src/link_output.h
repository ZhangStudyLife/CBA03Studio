#pragma once
#include "link_ipc.h"
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <ostream>
#include <utility>

// One producer (the CAN session) and one stdout writer. The mutex is never held during a pipe write.
class LinkOutput {
    static constexpr qsizetype traceBatch = 8 * 1024;
    static constexpr qsizetype traceLimit = 64 * 1024;
    static constexpr qsizetype queueLimit = 256 * 1024;
    std::function<void(QString)> fail;
    QByteArray frames; // Producer only.
    std::mutex mutex;
    std::condition_variable ready;
    QByteArray pending;
    bool closing = false, warned = false, overflow = false;

    void enqueue(const QByteArray &line) {
        std::unique_lock lock(mutex);
        if (overflow) {
            frames.resize(0);
            return;
        }
        const bool wake = pending.isEmpty();
        if (!frames.isEmpty()) {
            if (pending.size() + frames.size() <= traceLimit)
                pending.append(frames.constData(), frames.size());
            else if (!warned) {
                pending += eventLine("warning", {{"text", "工作台读取较慢，部分 CAN 跟踪记录已省略"}});
                warned = true;
            }
            frames.resize(0);
        }
        if (pending.size() + line.size() > queueLimit) {
            // Acknowledgements and samples must not disappear silently. End the session instead.
            overflow = true;
            const QString message = "工作台通信输出积压，已终止会话";
            pending += eventLine("fatal", {{"text", message}});
            lock.unlock();
            ready.notify_one();
            fail(message);
            return;
        }
        pending.append(line.constData(), line.size());
        lock.unlock();
        if (wake)
            ready.notify_one();
    }

  public:
    explicit LinkOutput(std::function<void(QString)> onFailure) : fail(std::move(onFailure)) {}
    void operator()(const QString &event, QJsonObject payload = {}) {
        if (event == "sample")
            payload["sampleMs"] =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
        const auto line = eventLine(event, std::move(payload));
        if (event == "frame") {
            frames += line;
            if (frames.size() >= traceBatch)
                flushTrace();
        } else
            enqueue(line);
    }
    void flushTrace() {
        if (!frames.isEmpty())
            enqueue({});
    }
    void close() {
        flushTrace();
        std::lock_guard lock(mutex);
        closing = true;
        ready.notify_one();
    }
    void writeTo(std::ostream &stream) {
        QByteArray batch;
        for (;;) {
            {
                std::unique_lock lock(mutex);
                ready.wait(lock, [&] { return closing || !pending.isEmpty(); });
                if (pending.isEmpty())
                    return;
                batch.swap(pending);
                warned = false;
            }
            if (!stream.write(batch.constData(), batch.size()).flush()) {
                fail("工作台通信输出已关闭");
                return;
            }
            batch.resize(0);
        }
    }
};
