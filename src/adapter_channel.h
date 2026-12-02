#pragma once
#include "buffered_channel.h"
#include <memory>

class AdapterChannel : public BufferedChannel {
  public:
    using BufferedChannel::BufferedChannel;
    virtual int open(int nominal, int data, bool detectApp, int savedRate) = 0;
    virtual void retainSpeed() {}
    virtual void shutdown() = 0;
};
std::unique_ptr<AdapterChannel> makeAdapter(std::function<bool()> cancel);
