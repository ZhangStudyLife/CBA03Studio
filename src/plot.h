#pragma once
#include <QtWidgets>
class Plot : public QWidget {
  public:
    explicit Plot(QColor color, QWidget *parent = nullptr);
    void add(double t, double y);
    void clear();

  protected:
    void paintEvent(QPaintEvent *) override;

  private:
    QColor color;
    QList<QPointF> points;
};
