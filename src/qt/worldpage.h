#ifndef SATOSHE_QT_WORLDPAGE_H
#define SATOSHE_QT_WORLDPAGE_H

#include "world/worldcanvas.h"
#include "world/garden/garden.h"

#include <QPoint>
#include <QWidget>

QT_BEGIN_NAMESPACE
class QLabel;
class QVBoxLayout;
class QPaintEvent;
class QMouseEvent;
class QWheelEvent;
class QStackedWidget;
class QTimer;
class QString;
QT_END_NAMESPACE

class ClientModel;
class ExplorePage;
class FaucetPage;
class WalletModel;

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

class GardenCanvasWidget : public QWidget
{
    Q_OBJECT

public:
    explicit GardenCanvasWidget(QWidget *parent = 0);
    void setSelectedItem(uint8_t item);
    void setCurrentHeight(uint32_t height);

Q_SIGNALS:
    void positionChanged(int x, int y);
    void operationFailed(const QString &message);

protected:
    void paintEvent(QPaintEvent *event);
    void mousePressEvent(QMouseEvent *event);
    void mouseMoveEvent(QMouseEvent *event);
    void mouseReleaseEvent(QMouseEvent *event);
    void wheelEvent(QWheelEvent *event);

private:
    uint8_t selectedItem;
    uint32_t currentHeight;
    double scale;
    int offsetX;
    int offsetY;
    QPoint dragLast;
    bool dragging;

    bool screenToCell(const QPoint &pos, int &x, int &y) const;
    void paintCell(int x, int y);
};

class WorldPage : public QWidget
{
    Q_OBJECT

public:
    explicit WorldPage(bool includeCanvas, bool includeGarden, bool includeFaucet,
                       bool includeExplore, QWidget *parent = 0);
    void setClientModel(ClientModel *clientModel);
    void setWalletModel(WalletModel *walletModel);

Q_SIGNALS:
    void donationRequested(const QString& address, const QString& label);

private:
    WorldCanvasWidget *canvasWidget;
    GardenCanvasWidget *gardenCanvasWidget;
    ExplorePage *explorePage;
    FaucetPage *faucetPage;
    QLabel *coordinateLabel;
    QLabel *colorLabel;
    QLabel *gardenCoordinateLabel;
    QLabel *gardenItemLabel;
    QLabel *gardenStatusLabel;
    QStackedWidget *viewStack;
    QTimer *gardenTimer;
    ClientModel *clientModel;

    void updateGardenStatus();
};

#endif
