#pragma once
#include "protocol.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>

class BufferedChannel : public Channel {
    using Clock = std::chrono::steady_clock;
    std::function<bool()> interrupted;
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<Frame> frames;
    std::atomic_bool busError = false;
    std::atomic_bool counterStatus = false;

  protected:
    void enqueue(Frame f) {
        f.receivedAt = Clock::now();
        std::lock_guard guard(mutex);
        if (frames.size() >= 32768)
            frames.pop_front();
        frames.push_back(std::move(f));
        ready.notify_one();
    }
    void reportError() {
        busError = true;
        ready.notify_one();
    }
    void reportCounterStatus() { counterStatus = true; }
    void clearError() {
        busError = false;
        counterStatus = false;
    }

  public:
    std::function<void(const Frame &)> observe, observeTx;
    explicit BufferedChannel(std::function<bool()> cancel) : interrupted(std::move(cancel)) {}
    void pump(bool monitoring = false) {
        std::unique_lock guard(mutex);
        if (frames.empty() && !busError && !counterStatus)
            return;
        std::deque<Frame> received;
        received.swap(frames);
        guard.unlock();
        if (observe)
            for (const auto &f : received) {
                if (interrupted())
                    break;
                observe(f);
            }
        const bool countersReported = counterStatus.exchange(false);
        require(!busError.exchange(false) && (monitoring || !countersReported), "CAN 总线报错");
    }
    void flush() override {
        std::lock_guard guard(mutex);
        frames.clear();
    }
    Frame wait(const std::function<bool(const Frame &)> &match, int ms) override {
        auto until = Clock::now() + std::chrono::milliseconds(ms);
        while (Clock::now() < until) {
            require(!interrupted(), "操作已中断");
            if (busError.exchange(false))
                throw CanNoReply("CAN 报错，请检查速率、接线及终端电阻");
            Frame f;
            {
                std::unique_lock guard(mutex);
                if (frames.empty())
                    ready.wait_until(guard, std::min(until, Clock::now() + std::chrono::milliseconds(20)));
                if (frames.empty())
                    continue;
                f = std::move(frames.front());
                frames.pop_front();
            }
            if (observe)
                observe(f);
            if (match(f)) {
                counterStatus = false;
                return f;
            }
        }
        if (counterStatus.exchange(false))
            throw CanNoReply("CAN 报错，请检查速率、接线及终端电阻");
        throw CanTimeout();
    }
};
