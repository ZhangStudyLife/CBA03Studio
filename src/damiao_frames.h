#pragma once
#include "protocol.h"
#include <dmcan.h>
#include <optional>
#include <algorithm>
#include <array>

inline std::optional<Frame> damiaoRx(const usb_rx_frame_t &raw) {
    if (raw.head.channel != 0 || raw.head.dir || raw.head.rtr)
        return {};
    // A Classic raw DLC of 9..15 still carries eight bytes. Only FD expands those codes.
    const int size = raw.head.canfd ? dmcan_utils_get_len_from_dlc(raw.head.dlc) : std::min<int>(raw.head.dlc, 8);
    return Frame{raw.head.can_id, QByteArray(reinterpret_cast<const char *>(raw.payload), size), bool(raw.head.ext),
                 bool(raw.head.canfd)};
}

inline QByteArray damiaoPayload(const Frame &f) {
    require(f.data.size() <= (f.fd ? 64 : 8), "CAN 帧长度无效");
    if (f.data.size() <= 8)
        return f.data;
    // The SDK accepts only exact DLC lengths and returns DLC zero for e.g. nine bytes.
    constexpr std::array fdLengths{12, 16, 20, 24, 32, 48, 64};
    return f.data.leftJustified(*std::lower_bound(fdLengths.begin(), fdLengths.end(), f.data.size()), 0);
}
