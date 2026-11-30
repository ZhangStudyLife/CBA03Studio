#pragma once
#include <QtWidgets>
class Plot : public QWidget {
  public:
    explicit Plot(QWidget *parent = nullptr);
    void add(double y);
    void clear();
    QString unit;

  protected:
    void paintEvent(QPaintEvent *) override;

  private:
    QElapsedTimer time;
    QList<QPointF> points;
};
