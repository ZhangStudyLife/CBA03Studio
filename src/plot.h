#pragma once
#include <QtWidgets>
class Plot : public QWidget {
  public:
    explicit Plot(QWidget *parent = nullptr);
    void add(double t, double y);
    void clear();
    QString unit;

  protected:
    void paintEvent(QPaintEvent *) override;

  private:
    QList<QPointF> points;
};
