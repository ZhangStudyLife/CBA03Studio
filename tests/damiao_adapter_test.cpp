#include "damiao_frames.h"
#include <iostream>
int main() {
    try {
        usb_rx_frame_t wire{};
        wire.head.can_id = 0x12345;
        wire.head.ext = wire.head.canfd = 1;
        wire.head.dlc = 9;
        wire.payload[11] = 0x93;
        auto frame = damiaoRx(wire);
        require(frame && frame->fd && frame->ext && frame->id == 0x12345 && frame->data.size() == 12 &&
                    quint8(frame->data.back()) == 0x93,
                "FD RX mapping");
        wire.head.canfd = 0;
        for (int dlc = 0; dlc < 16; ++dlc) {
            wire.head.dlc = dlc;
            frame = damiaoRx(wire);
            require(frame && !frame->fd && frame->data.size() == std::min(dlc, 8), "Classic DLC is not an FD length");
        }
        wire.head.dir = 1;
        require(!damiaoRx(wire), "accepted TX echo");
        wire.head.dir = 0;
        wire.head.rtr = 1;
        require(!damiaoRx(wire), "accepted RTR");
        wire.head.rtr = 0;
        wire.head.channel = 1;
        require(!damiaoRx(wire), "accepted another channel");
        require(damiaoPayload({1, QByteArray(9, 'x'), true, true}) == QByteArray(9, 'x') + QByteArray(3, 0),
                "FD DLC padding");
        for (int size = 0; size <= 64; ++size) {
            QByteArray input(size, 'x');
            auto padded = damiaoPayload({1, input, true, true});
            require(padded.startsWith(input) && padded.mid(size) == QByteArray(padded.size() - size, 0) &&
                        dmcan_utils_get_len_from_dlc(dmcan_utils_get_dlc_from_len(padded.size())) == padded.size(),
                    "invalid wire length or payload");
        }
        try {
            damiaoPayload({1, QByteArray(9, 'x'), false, false});
            return 2;
        } catch (const std::runtime_error &) {
        }
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
