#include "plot.h"
#include <limits>
#include <iostream>

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QColor ink("#087c69");
    Plot plot(ink);
    plot.resize(400, 160);
    auto render = [&] {
        QImage image(plot.size(), QImage::Format_RGB32);
        image.fill(Qt::white);
        plot.render(&image);
        return image;
    };
    auto empty = render();
    plot.add(0, std::numeric_limits<double>::quiet_NaN());
    if (render() != empty)
        return 1;
    for (int i = 0; i <= 300; ++i)
        plot.add(i / 25., i / 25.);
    auto trace = render();
    int colored = 0;
    for (int y = 0; y < trace.height(); ++y)
        for (int x = 0; x < trace.width(); ++x)
            if (trace.pixelColor(x, y) == ink)
                ++colored;
    if (colored < 60) {
        std::cerr << "No continuous trace\n";
        return 2;
    }
    plot.add(30, 4);
    auto expired = render();
    plot.clear();
    plot.add(30, 4);
    if (render() != expired)
        return 3;
    plot.clear();
    if (render() != empty)
        return 4;

    // Samples separated by a gap are visible, without a line crossing the gap.
    plot.add(3, 0);
    plot.add(6, 1);
    plot.add(9, 0);
    const auto isolated = render();
    auto hasInk = [&](int left, int right) {
        for (int y = 18; y < isolated.height() - 24; ++y)
            for (int x = left; x <= right; ++x)
                if (isolated.pixelColor(x, y).red() < 70)
                    return true;
        return false;
    };
    if (!hasInk(222, 229) || !hasInk(301, 308) || !hasInk(381, 383) || hasInk(245, 287))
        return 5;

    // A restarted clock begins a new series. Equal timestamps replace the previous value.
    plot.add(1, 7);
    plot.add(1, 2);
    const auto restarted = render();
    plot.clear();
    plot.add(1, 2);
    if (render() != restarted)
        return 6;
}
