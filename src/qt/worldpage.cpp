#include "worldpage.h"

#include "guiutil.h"

#include "util.h"

#include <QAbstractButton>
#include <QButtonGroup>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QDir>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

static const QRgb WORLD_PALETTE[16] = {
    qRgb(255, 255, 255), qRgb(0, 0, 0), qRgb(136, 136, 136),
    qRgb(255, 0, 0), qRgb(255, 128, 0), qRgb(255, 255, 0),
    qRgb(0, 255, 0), qRgb(0, 255, 255), qRgb(0, 128, 255),
    qRgb(0, 0, 255), qRgb(128, 0, 255), qRgb(255, 0, 255),
    qRgb(128, 64, 0), qRgb(255, 192, 203), qRgb(128, 128, 0),
    qRgb(0, 128, 128)
};

WorldCanvasWidget::WorldCanvasWidget(QWidget *parent) :
    QWidget(parent),
    selected(0),
    scale(2.0),
    offsetX(0),
    offsetY(0),
    dragging(false)
{
    setAutoFillBackground(true);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);

    QString dataDir = GUIUtil::boostPathToQString(GetDataDir(true));
    filename = (dataDir + QDir::separator() + "world.dat").toLocal8Bit().constData();
    world.load(filename);
}

QColor WorldCanvasWidget::selectedColor() const
{
    return QColor(QRgb(WORLD_PALETTE[selected]));
}

bool WorldCanvasWidget::screenToCell(const QPoint &pos, int &x, int &y) const
{
    x = (int)((pos.x() - offsetX) / scale);
    y = (int)((pos.y() - offsetY) / scale);
    if (x < 0 || y < 0 || x >= (int)WorldCanvas::WIDTH || y >= (int)WorldCanvas::HEIGHT)
        return false;
    return true;
}

void WorldCanvasWidget::setSelectedColor(int color)
{
    if (color >= 0 && color < 16) {
        selected = color;
        Q_EMIT colorChanged(selected);
        update();
    }
}

void WorldCanvasWidget::paintCell(int x, int y)
{
    unsigned char before = world.get((unsigned int)x, (unsigned int)y);
    world.set((unsigned int)x, (unsigned int)y, (unsigned char)selected);
    if (before != (unsigned char)selected)
        world.save(filename);
}

void WorldCanvasWidget::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.fillRect(rect(), QColor(48, 48, 48));

    int xStart = qMax(0, (int)(-offsetX / scale));
    int yStart = qMax(0, (int)(-offsetY / scale));
    int xEnd = qMin((int)WorldCanvas::WIDTH,
                    (int)((width() - offsetX) / scale) + 1);
    int yEnd = qMin((int)WorldCanvas::HEIGHT,
                    (int)((height() - offsetY) / scale) + 1);

    for (int y = yStart; y < yEnd; ++y) {
        for (int x = xStart; x < xEnd; ++x) {
            QRectF cell(offsetX + x * scale, offsetY + y * scale, scale, scale);
            painter.fillRect(cell, QColor(QRgb(WORLD_PALETTE[world.get(x, y)])));
        }
    }

    painter.setPen(QColor(180, 180, 180));
    painter.drawRect(offsetX - 1, offsetY - 1,
                     (int)(WorldCanvas::WIDTH * scale) + 1,
                     (int)(WorldCanvas::HEIGHT * scale) + 1);
}

void WorldCanvasWidget::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        int x, y;
        if (screenToCell(event->pos(), x, y)) {
            paintCell(x, y);
            Q_EMIT positionChanged(x, y);
            update();
        }
    } else if (event->button() == Qt::MiddleButton || event->button() == Qt::RightButton) {
        dragging = true;
        dragLast = event->pos();
        setCursor(Qt::ClosedHandCursor);
    }
}

void WorldCanvasWidget::mouseMoveEvent(QMouseEvent *event)
{
    int x, y;
    if (screenToCell(event->pos(), x, y))
        Q_EMIT positionChanged(x, y);
    else
        Q_EMIT positionChanged(-1, -1);

    if (dragging) {
        QPoint delta = event->pos() - dragLast;
        dragLast = event->pos();
        offsetX += delta.x();
        offsetY += delta.y();
        update();
    } else if (event->buttons() & Qt::LeftButton) {
        if (screenToCell(event->pos(), x, y)) {
            paintCell(x, y);
            update();
        }
    }
}

void WorldCanvasWidget::mouseReleaseEvent(QMouseEvent *event)
{
    if ((event->button() == Qt::MiddleButton || event->button() == Qt::RightButton) && dragging) {
        dragging = false;
        setCursor(Qt::ArrowCursor);
    }
}

void WorldCanvasWidget::wheelEvent(QWheelEvent *event)
{
    QPoint pos = event->pos();
    double oldScale = scale;
    double worldX = (pos.x() - offsetX) / oldScale;
    double worldY = (pos.y() - offsetY) / oldScale;

    if (event->angleDelta().y() > 0)
        scale = qMin(16.0, scale * 1.25);
    else
        scale = qMax(0.5, scale / 1.25);

    offsetX = (int)(pos.x() - worldX * scale);
    offsetY = (int)(pos.y() - worldY * scale);
    update();
}

WorldPage::WorldPage(QWidget *parent) : QWidget(parent)
{
    canvasWidget = new WorldCanvasWidget(this);
    QButtonGroup *paletteGroup = new QButtonGroup(this);
    paletteGroup->setExclusive(true);

    QVBoxLayout *layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);

    QHBoxLayout *statusLayout = new QHBoxLayout();
    coordinateLabel = new QLabel(tr("X: -, Y: -"));
    colorLabel = new QLabel(tr("Color: 1"));
    statusLayout->addWidget(coordinateLabel);
    statusLayout->addStretch();
    statusLayout->addWidget(colorLabel);
    layout->addLayout(statusLayout);

    QHBoxLayout *paletteLayout = new QHBoxLayout();
    paletteLayout->setSpacing(2);
    for (int i = 0; i < 16; ++i) {
        QToolButton *button = new QToolButton(this);
        button->setAutoRaise(false);
        button->setCheckable(true);
        button->setFixedSize(24, 24);
        button->setStyleSheet(QString("background-color: %1").arg(QColor(QRgb(WORLD_PALETTE[i])).name()));
        button->setProperty("worldColor", i);
        paletteGroup->addButton(button, i);
        paletteLayout->addWidget(button);
        connect(button, &QAbstractButton::toggled, this, [this, i](bool checked) {
            if (checked)
                canvasWidget->setSelectedColor(i);
        });
        if (i == 0)
            button->setChecked(true);
    }
    paletteLayout->addStretch();
    layout->addLayout(paletteLayout);
    layout->addWidget(canvasWidget, 1);

    connect(canvasWidget, &WorldCanvasWidget::positionChanged,
            this, [this](int x, int y) {
        if (x >= 0)
            coordinateLabel->setText(tr("X: %1, Y: %2").arg(x).arg(y));
        else
            coordinateLabel->setText(tr("X: -, Y: -"));
    });
    connect(canvasWidget, &WorldCanvasWidget::colorChanged,
            this, [this](int color) {
        colorLabel->setText(tr("Color: %1").arg(color + 1));
    });
}
