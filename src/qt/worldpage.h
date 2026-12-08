#ifndef SATOSHE_QT_WORLDPAGE_H
#define SATOSHE_QT_WORLDPAGE_H

#include "world/worldcanvas.h"

#include <QPoint>
#include <QWidget>

QT_BEGIN_NAMESPACE
class QLabel;
class QVBoxLayout;
class QPaintEvent;
class QMouseEvent;
class QWheelEvent;
QT_END_NAMESPACE

class WorldCanvasWidget : public QWidget
{
    Q_OBJECT

public:
    explicit WorldCanvasWidget(QWidget *parent = 0);
    QColor selectedColor() const;

Q_SIGNALS:
    void positionChanged(int x, int y);
    void colorChanged(int color);

protected:
    void paintEvent(QPaintEvent *event);
    void mousePressEvent(QMouseEvent *event);
    void mouseMoveEvent(QMouseEvent *event);
    void mouseReleaseEvent(QMouseEvent *event);
    void wheelEvent(QWheelEvent *event);

private:
    WorldCanvas world;
    std::string filename;
    int selected;
    double scale;
    int offsetX;
    int offsetY;
    QPoint dragLast;
    bool dragging;

    bool screenToCell(const QPoint &pos, int &x, int &y) const;
    void setSelectedColor(int color);
    void paintCell(int x, int y);

    friend class WorldPage;
};

class WorldPage : public QWidget
{
    Q_OBJECT

public:
    explicit WorldPage(QWidget *parent = 0);

private:
    WorldCanvasWidget *canvasWidget;
    QLabel *coordinateLabel;
    QLabel *colorLabel;
};

#endif
