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
    bool busError = false, overflow = false;
    std::atomic_bool counterStatus = false;

    // Called under mutex. A partial stream must not satisfy the next transaction.
    void checkReceiveError() {
        if (!busError && !overflow)
            return;
        frames.clear();
        busError = false;
        counterStatus = false;
        if (overflow) {
            overflow = false;
            throw std::runtime_error("CAN 接收队列溢出，报文已丢失");
        }
        throw CanNoReply("CAN 报错，请检查速率、接线及终端电阻");
    }

  protected:
    void enqueue(Frame f) {
        f.receivedAt = Clock::now();
        std::lock_guard guard(mutex);
        if (frames.size() >= 32768) {
            overflow = true;
            return;
        }
        frames.push_back(std::move(f));
        if (frames.size() == 1)
            ready.notify_one();
    }
    void reportError() {
        std::lock_guard guard(mutex);
        busError = true;
        ready.notify_one();
    }
    void reportCounterStatus() { counterStatus = true; }
    void clearError() {
        std::lock_guard guard(mutex);
        busError = false;
        counterStatus = false;
    }

  public:
    std::function<void(const Frame &)> observe, observeTx;
    explicit BufferedChannel(std::function<bool()> cancel) : interrupted(std::move(cancel)) {}
    void pump(bool monitoring = false) {
        std::unique_lock guard(mutex);
        checkReceiveError();
        if (frames.empty() && !counterStatus)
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
        guard.lock();
        checkReceiveError();
        guard.unlock();
        const bool countersReported = counterStatus.exchange(false);
        require(monitoring || !countersReported, "CAN 总线报错");
    }
    void flush() override {
        std::lock_guard guard(mutex);
        frames.clear();
        overflow = false;
    }
    Frame wait(const std::function<bool(const Frame &)> &match, int ms) override {
        auto until = Clock::now() + std::chrono::milliseconds(ms);
        while (Clock::now() < until) {
            require(!interrupted(), "操作已中断");
            Frame f;
            {
                std::unique_lock guard(mutex);
                if (frames.empty())
                    ready.wait_until(guard, std::min(until, Clock::now() + std::chrono::milliseconds(20)),
                                     [&] { return busError || !frames.empty(); });
                checkReceiveError();
                if (frames.empty())
                    continue;
                f = std::move(frames.front());
                frames.pop_front();
            }
            if (observe)
                observe(f);
            require(!interrupted(), "操作已中断");
            if (match(f)) {
                std::lock_guard guard(mutex);
                checkReceiveError();
                counterStatus = false;
                return f;
            }
        }
        require(!interrupted(), "操作已中断");
        if (counterStatus.exchange(false))
            throw CanNoReply("CAN 报错，请检查速率、接线及终端电阻");
        throw CanTimeout();
    }
};
