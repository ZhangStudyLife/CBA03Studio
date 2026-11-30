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

  protected:
    void enqueue(Frame f) {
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
    void clearError() { busError = false; }

  public:
    std::function<void(const Frame &)> observe, observeTx;
    explicit BufferedChannel(std::function<bool()> cancel) : interrupted(std::move(cancel)) {}
    void pump() {
        std::deque<Frame> received;
        {
            std::lock_guard guard(mutex);
            received.swap(frames);
        }
        for (const auto &f : received)
            if (observe)
                observe(f);
        require(!busError.exchange(false), "CAN 总线报错");
    }
    void flush() override {
        std::lock_guard guard(mutex);
        frames.clear();
    }
    Frame wait(const std::function<bool(const Frame &)> &match, int ms) override {
        auto until = Clock::now() + std::chrono::milliseconds(ms);
        while (Clock::now() < until) {
            require(!interrupted(), "操作已中断");
            require(!busError.exchange(false), "CAN 报错，请检查速率、接线及终端电阻");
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
            if (match(f))
                return f;
        }
        throw CanTimeout();
    }
};
