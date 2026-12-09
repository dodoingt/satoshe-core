#include "worldpage.h"

#include "clientmodel.h"
#include "explorepage.h"
#include "faucetpage.h"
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
#include <QStackedWidget>
#include <QTimer>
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

static QColor GardenItemColor(const std::string& state)
{
    if (state == "SEED") return QColor(139, 90, 43);
    if (state == "SPROUT") return QColor(90, 180, 70);
    if (state == "FLOWER") return QColor(240, 190, 65);
    if (state == "TREE") return QColor(30, 120, 55);
    if (state == "WATER") return QColor(45, 130, 220);
    if (state == "STONE") return QColor(120, 120, 120);
    return QColor(48, 48, 48);
}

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

GardenCanvasWidget::GardenCanvasWidget(QWidget *parent) :
    QWidget(parent),
    selectedItem(Garden::SEED),
    currentHeight(0),
    scale(10.0),
    offsetX(0),
    offsetY(0),
    dragging(false)
{
    setAutoFillBackground(true);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
}

void GardenCanvasWidget::setSelectedItem(uint8_t item)
{
    if (Garden::IsValidItem(item)) {
        selectedItem = item;
        update();
    }
}

void GardenCanvasWidget::setCurrentHeight(uint32_t height)
{
    if (currentHeight != height) {
        currentHeight = height;
        update();
    }
}

bool GardenCanvasWidget::screenToCell(const QPoint &pos, int &x, int &y) const
{
    x = (int)((pos.x() - offsetX) / scale);
    y = (int)((pos.y() - offsetY) / scale);
    return x >= 0 && y >= 0 && x < (int)Garden::WIDTH && y < (int)Garden::HEIGHT;
}

void GardenCanvasWidget::paintCell(int x, int y)
{
    if (!Garden::SubmitLocal(x, y, selectedItem)) {
        std::string error;
        QString message = tr("Unable to apply Garden operation");
        if (Garden::GetManager().LastError(error))
            message += QString(": ") + QString::fromStdString(error);
        Q_EMIT operationFailed(message);
        return;
    }
    update();
}

void GardenCanvasWidget::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.fillRect(rect(), QColor(48, 48, 48));

    Garden::Snapshot snapshot = Garden::GetManager().GetSnapshot(currentHeight);
    int xStart = qMax(0, (int)(-offsetX / scale));
    int yStart = qMax(0, (int)(-offsetY / scale));
    int xEnd = qMin((int)Garden::WIDTH, (int)((width() - offsetX) / scale) + 1);
    int yEnd = qMin((int)Garden::HEIGHT, (int)((height() - offsetY) / scale) + 1);

    for (int y = yStart; y < yEnd; ++y) {
        for (int x = xStart; x < xEnd; ++x) {
            std::string state = Garden::GrowthName(snapshot.cells, x, y, currentHeight);
            QRectF cell(offsetX + x * scale, offsetY + y * scale, scale, scale);
            painter.fillRect(cell, GardenItemColor(state));
            if (scale >= 4.0) {
                painter.setPen(QColor(75, 75, 75));
                painter.drawRect(cell);
            }
        }
    }

    painter.setPen(QColor(180, 180, 180));
    painter.drawRect(offsetX - 1, offsetY - 1,
                     (int)(Garden::WIDTH * scale) + 1,
                     (int)(Garden::HEIGHT * scale) + 1);
}

void GardenCanvasWidget::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        int x, y;
        if (screenToCell(event->pos(), x, y)) {
            paintCell(x, y);
            Q_EMIT positionChanged(x, y);
        }
    } else if (event->button() == Qt::MiddleButton || event->button() == Qt::RightButton) {
        dragging = true;
        dragLast = event->pos();
        setCursor(Qt::ClosedHandCursor);
    }
}

void GardenCanvasWidget::mouseMoveEvent(QMouseEvent *event)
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
    }
}

void GardenCanvasWidget::mouseReleaseEvent(QMouseEvent *event)
{
    if ((event->button() == Qt::MiddleButton || event->button() == Qt::RightButton) && dragging) {
        dragging = false;
        setCursor(Qt::ArrowCursor);
    }
}

void GardenCanvasWidget::wheelEvent(QWheelEvent *event)
{
    QPoint pos = event->pos();
    double worldX = (pos.x() - offsetX) / scale;
    double worldY = (pos.y() - offsetY) / scale;
    scale = event->angleDelta().y() > 0 ? qMin(32.0, scale * 1.25) : qMax(2.0, scale / 1.25);
    offsetX = (int)(pos.x() - worldX * scale);
    offsetY = (int)(pos.y() - worldY * scale);
    update();
}

WorldPage::WorldPage(bool includeCanvas, bool includeGarden, bool includeFaucet,
                     bool includeExplore, QWidget *parent) :
    QWidget(parent),
    canvasWidget(0),
    gardenCanvasWidget(0),
    explorePage(0),
    faucetPage(0),
    coordinateLabel(0),
    colorLabel(0),
    gardenCoordinateLabel(0),
    gardenItemLabel(0),
    gardenStatusLabel(0),
    viewStack(new QStackedWidget(this)),
    gardenTimer(new QTimer(this)),
    clientModel(0)
{
    QVBoxLayout *layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    int canvasIndex = -1;
    int gardenIndex = -1;
    int faucetIndex = -1;
    int exploreIndex = -1;

    if (includeCanvas) {
        QWidget *canvasView = new QWidget(viewStack);
        QVBoxLayout *canvasLayout = new QVBoxLayout(canvasView);
        QButtonGroup *paletteGroup = new QButtonGroup(canvasView);
        paletteGroup->setExclusive(true);
        canvasWidget = new WorldCanvasWidget(canvasView);
        QHBoxLayout *statusLayout = new QHBoxLayout();
        coordinateLabel = new QLabel(tr("X: -, Y: -"), canvasView);
        colorLabel = new QLabel(tr("Color: 1"), canvasView);
        statusLayout->addWidget(coordinateLabel);
        statusLayout->addStretch();
        statusLayout->addWidget(colorLabel);
        canvasLayout->addLayout(statusLayout);

        QHBoxLayout *paletteLayout = new QHBoxLayout();
        paletteLayout->setSpacing(2);
        for (int i = 0; i < 16; ++i) {
            QToolButton *button = new QToolButton(canvasView);
            button->setAutoRaise(false);
            button->setCheckable(true);
            button->setFixedSize(24, 24);
            button->setStyleSheet(QString("background-color: %1").arg(QColor(QRgb(WORLD_PALETTE[i])).name()));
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
        canvasLayout->addLayout(paletteLayout);
        canvasLayout->addWidget(canvasWidget, 1);
        canvasIndex = viewStack->addWidget(canvasView);

        connect(canvasWidget, &WorldCanvasWidget::positionChanged,
                this, [this](int x, int y) {
            coordinateLabel->setText(x >= 0 ? tr("X: %1, Y: %2").arg(x).arg(y) : tr("X: -, Y: -"));
        });
        connect(canvasWidget, &WorldCanvasWidget::colorChanged,
                this, [this](int color) {
            colorLabel->setText(tr("Color: %1").arg(color + 1));
        });
    }

    if (includeGarden) {
        Garden::Initialize();
        QWidget *gardenView = new QWidget(viewStack);
        QVBoxLayout *gardenLayout = new QVBoxLayout(gardenView);
        QHBoxLayout *gardenStatus = new QHBoxLayout();
        gardenCoordinateLabel = new QLabel(tr("X: -, Y: -"), gardenView);
        gardenItemLabel = new QLabel(tr("Item: SEED"), gardenView);
        gardenStatusLabel = new QLabel(gardenView);
        gardenStatus->addWidget(gardenCoordinateLabel);
        gardenStatus->addWidget(gardenItemLabel);
        gardenStatus->addStretch();
        gardenStatus->addWidget(gardenStatusLabel);
        gardenLayout->addLayout(gardenStatus);

        QHBoxLayout *gardenPalette = new QHBoxLayout();
        QButtonGroup *gardenPaletteGroup = new QButtonGroup(gardenView);
        gardenPaletteGroup->setExclusive(true);
        gardenCanvasWidget = new GardenCanvasWidget(gardenView);
        const uint8_t items[] = {Garden::EMPTY, Garden::SEED, Garden::WATER, Garden::STONE};
        for (unsigned int i = 0; i < sizeof(items) / sizeof(items[0]); ++i) {
            QToolButton *button = new QToolButton(gardenView);
            button->setText(QString::fromStdString(Garden::ItemName(items[i])));
            button->setCheckable(true);
            gardenPaletteGroup->addButton(button, items[i]);
            gardenPalette->addWidget(button);
            uint8_t item = items[i];
            connect(button, &QAbstractButton::toggled, this, [this, item](bool checked) {
                if (checked) {
                    gardenCanvasWidget->setSelectedItem(item);
                    gardenItemLabel->setText(tr("Item: %1").arg(QString::fromStdString(Garden::ItemName(item))));
                }
            });
            if (items[i] == Garden::SEED)
                button->setChecked(true);
        }
        gardenPalette->addStretch();
        gardenLayout->addLayout(gardenPalette);

        gardenLayout->addWidget(gardenCanvasWidget, 1);
        gardenIndex = viewStack->addWidget(gardenView);
        connect(gardenCanvasWidget, &GardenCanvasWidget::positionChanged,
                this, [this](int x, int y) {
            gardenCoordinateLabel->setText(x >= 0 ? tr("X: %1, Y: %2").arg(x).arg(y) : tr("X: -, Y: -"));
        });
        connect(gardenCanvasWidget, &GardenCanvasWidget::operationFailed,
                this, [this](const QString& message) {
            gardenStatusLabel->setText(message);
        });
        connect(gardenTimer, &QTimer::timeout, this, &WorldPage::updateGardenStatus);
        gardenTimer->start(1000);
        updateGardenStatus();
    }

    if (includeFaucet) {
        faucetPage = new FaucetPage(viewStack);
        faucetIndex = viewStack->addWidget(faucetPage);
        connect(faucetPage, &FaucetPage::donationRequested,
                this, &WorldPage::donationRequested);
    }

    if (includeExplore) {
        explorePage = new ExplorePage(viewStack);
        exploreIndex = viewStack->addWidget(explorePage);
    }

    if (viewStack->count() > 1) {
        QHBoxLayout *modeLayout = new QHBoxLayout();
        if (canvasIndex >= 0) {
            QPushButton *button = new QPushButton(tr("Canvas"), this);
            modeLayout->addWidget(button);
            connect(button, &QPushButton::clicked, this, [this, canvasIndex]() { viewStack->setCurrentIndex(canvasIndex); });
        }
        if (gardenIndex >= 0) {
            QPushButton *button = new QPushButton(tr("Garden"), this);
            modeLayout->addWidget(button);
            connect(button, &QPushButton::clicked, this, [this, gardenIndex]() { viewStack->setCurrentIndex(gardenIndex); });
        }
        if (faucetIndex >= 0) {
            QPushButton *button = new QPushButton(tr("Faucet"), this);
            modeLayout->addWidget(button);
            connect(button, &QPushButton::clicked, this, [this, faucetIndex]() { viewStack->setCurrentIndex(faucetIndex); });
        }
        if (exploreIndex >= 0) {
            QPushButton *button = new QPushButton(tr("Explore"), this);
            modeLayout->addWidget(button);
            connect(button, &QPushButton::clicked, this, [this, exploreIndex]() { viewStack->setCurrentIndex(exploreIndex); });
        }
        modeLayout->addStretch();
        layout->addLayout(modeLayout);
    }
    layout->addWidget(viewStack, 1);
}

void WorldPage::setClientModel(ClientModel *model)
{
    clientModel = model;
    updateGardenStatus();
    if (explorePage)
        explorePage->setClientModel(model);
}

void WorldPage::setWalletModel(WalletModel *model)
{
    if (faucetPage)
        faucetPage->setWalletModel(model);
    if (explorePage)
        explorePage->setWalletModel(model);
}

void WorldPage::updateGardenStatus()
{
    if (!gardenCanvasWidget)
        return;
    int height = clientModel ? clientModel->getNumBlocks() : 0;
    int peers = clientModel ? clientModel->getNumConnections() : 0;
    gardenCanvasWidget->setCurrentHeight(height < 0 ? 0 : (uint32_t)height);
    std::string error;
    QString status = tr("Height: %1 | Peers: %2%3")
        .arg(height)
        .arg(peers)
        .arg(peers == 0 ? tr(" (local only)") : QString());
    if (Garden::GetManager().LastError(error))
        status += tr(" | Garden warning: %1").arg(QString::fromStdString(error));
    gardenStatusLabel->setText(status);
    gardenCanvasWidget->update();
}
