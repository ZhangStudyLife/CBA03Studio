#pragma once
#include "protocol.h"

inline constexpr int classicRates[] = {1000000, 500000, 250000, 200000, 125000, 100000, 62500, 50000};
inline constexpr int fdRates[] = {2000000, 4000000, 5000000};

struct DetectedRate {
    int rate;
    QByteArray reply;
};

int appListenRate(int selected, int saved, int adapterRate);
QList<int> connectionRates(int selected, int lastGood, bool legacy);
DetectedRate detectRate(Protocol &proto, const QList<int> &rates, int active, bool legacy,
                        const std::function<void(int, bool)> &progress);
