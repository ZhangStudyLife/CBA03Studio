#include "plot.h"
#include <cmath>
namespace {
constexpr double history = 12.0;
constexpr double gap = 0.6;
} // namespace

Plot::Plot(QColor color, QWidget *parent) : QWidget(parent), color(color) {
    setMinimumSize(220, 90);
    setAttribute(Qt::WA_OpaquePaintEvent);
}
void Plot::add(double t, double y) {
    if (!std::isfinite(t) || !std::isfinite(y))
        return;
    if (!points.isEmpty() && t < points.constLast().x())
        points.clear();
    if (!points.isEmpty() && t == points.constLast().x())
        points.last().setY(y);
    else
        points.append({t, y});
    while (points.constFirst().x() < t - history)
        points.removeFirst();
    update();
}
void Plot::clear() {
    points.clear();
    update();
}
void Plot::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), Qt::white);
    QRectF r = QRectF(rect()).adjusted(68, 18, -17, -24);
    p.setFont(QFont("Segoe UI", 8));
    if (r.height() < 20 || r.width() < 20)
        return;
    double hi = 1, lo = -1;
    if (!points.isEmpty()) {
        hi = lo = points.first().y();
        for (auto v : points) {
            hi = qMax(hi, v.y());
            lo = qMin(lo, v.y());
        }
        double pad = qMax((hi - lo) * 0.12, qMax(0.002, std::abs(hi) * 0.005));
        hi += pad;
        lo -= pad;
    }
    for (int i = 0; i <= 4; i++) {
        double y = r.top() + i * r.height() / 4, x = r.left() + i * r.width() / 4;
        p.setPen(QColor("#e4ecec"));
        p.drawLine(QPointF(r.left(), y), QPointF(r.right(), y));
        p.drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
        p.setPen(QColor("#597277"));
        p.drawText(QRectF(1, y - 9, 61, 18), Qt::AlignRight | Qt::AlignVCenter,
                   QString::number(hi - (hi - lo) * i / 4, 'g', 4));
        p.drawText(QRectF(x - 20, r.bottom() + 4, 40, 18), Qt::AlignCenter, QString("%1 s").arg(history * (i - 4) / 4));
    }
    if (points.isEmpty()) {
        p.drawText(r, Qt::AlignCenter, "等待实时反馈");
        return;
    }
    // A single stroked path is costly to rasterize when many steep segments overlap.
    // Square caps cover the joins while keeping each segment independent.
    p.setClipRect(r);
    p.setPen(QPen(color, 2, Qt::SolidLine, Qt::SquareCap));
    const double now = points.constLast().x(), sx = r.width() / history, sy = r.height() / (hi - lo);
    QPointF previous;
    for (qsizetype i = 0; i < points.size(); ++i) {
        const auto v = points.at(i);
        const QPointF pt(r.right() + (v.x() - now) * sx, r.bottom() - (v.y() - lo) * sy);
        if (i > 0 && v.x() - points.at(i - 1).x() <= gap)
            p.drawLine(previous, pt);
        else if (i + 1 == points.size() || points.at(i + 1).x() - v.x() > gap)
            p.drawPoint(pt);
        previous = pt;
    }
}
