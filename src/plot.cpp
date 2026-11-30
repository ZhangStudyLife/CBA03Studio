#include "plot.h"
#include <cmath>
Plot::Plot(QWidget *parent) : QWidget(parent) {
    time.start();
    setMinimumSize(260, 110);
}
void Plot::add(double y) {
    if (!std::isfinite(y))
        return;
    const double t = time.elapsed() / 1000.;
    points.append({t, y});
    while (!points.isEmpty() && points.first().x() < t - 12)
        points.removeFirst();
    update();
}
void Plot::clear() {
    points.clear();
    time.restart();
    update();
}
void Plot::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), QColor("#ffffff"));
    QRectF r = QRectF(rect()).adjusted(68, 18, -17, -24);
    p.setPen(QColor("#dfdfdf"));
    p.drawRect(rect().adjusted(0, 0, -1, -1));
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
        p.setPen(QColor("#dfdfdf"));
        p.drawLine(QPointF(r.left(), y), QPointF(r.right(), y));
        p.drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
        p.setPen(QColor("#5e5e5e"));
        p.drawText(QRectF(1, y - 9, 61, 18), Qt::AlignRight | Qt::AlignVCenter,
                   QString::number(hi - (hi - lo) * i / 4, 'g', 4));
        p.drawText(QRectF(x - 20, r.bottom() + 4, 40, 18), Qt::AlignCenter, QString("%1 s").arg(-12 + 3 * i));
    }
    if (points.isEmpty()) {
        p.drawText(r, Qt::AlignCenter, "等待实时反馈");
        return;
    }
    double now = points.last().x();
    QPainterPath path;
    bool first = true;
    double prev = 0;
    for (auto v : points) {
        QPointF pt(r.right() + (v.x() - now) * r.width() / 12,
                   r.bottom() - (v.y() - lo) * r.height() / (hi - lo));
        if (first || v.x() - prev > 0.6)
            path.moveTo(pt);
        else
            path.lineTo(pt);
        first = false;
        prev = v.x();
    }
    p.setClipRect(r);
    p.setPen(QPen(QColor("#242424"), 2));
    p.drawPath(path);
}
