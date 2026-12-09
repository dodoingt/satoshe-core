#ifndef SATOSHE_QT_EXPLOREPAGE_H
#define SATOSHE_QT_EXPLOREPAGE_H

#include "world/explore/explore.h"

#include <QWidget>

class ClientModel;
class QLabel;
class QListWidget;
class QLineEdit;
class QCheckBox;
class QTimer;
class QNetworkAccessManager;
class QJsonArray;
class QProgressBar;
class WalletModel;

class ExploreMapWidget : public QWidget
{
    Q_OBJECT
public:
    explicit ExploreMapWidget(QWidget *parent = 0);

Q_SIGNALS:
    void positionChanged(int32_t x, int32_t y);

public Q_SLOTS:
    void refresh();

protected:
    void paintEvent(QPaintEvent *event);
    void keyPressEvent(QKeyEvent *event);

private:
    int64_t lastMove;
};

class ExplorePage : public QWidget
{
    Q_OBJECT
public:
    explicit ExplorePage(QWidget *parent = 0);
    void setClientModel(ClientModel *model);
    void setWalletModel(WalletModel *model);

private Q_SLOTS:
    void updateStatus();
    void changeName();
    void toggleName(bool checked);
    void togglePlayers(bool checked);
    void addBookmark();
    void showPlayerMenu(const QPoint& pos);
    void joinTreasure();
    void refreshTreasure();

private:
    ExploreMapWidget *mapWidget;
    QLabel *positionLabel;
    QLabel *chunkLabel;
    QLabel *terrainLabel;
    QLabel *networkLabel;
    QLabel *sensorLabel;
    QProgressBar *sensorProgress;
    QLabel *roundLabel;
    QLabel *faucetLabel;
    QListWidget *playersList;
    QLineEdit *nameEdit;
    QCheckBox *publishName;
    QCheckBox *showPlayers;
    QCheckBox *sensorSound;
    QCheckBox *reduceMotion;
    QLineEdit *faucetEndpoint;
    QLineEdit *faucetUser;
    QLineEdit *faucetPassword;
    QLineEdit *receivingAddress;
    QLineEdit *treasureId;
    QNetworkAccessManager *network;
    QTimer *refreshTimer;
    ClientModel *clientModel;
    WalletModel *walletModel;
    int64_t lastBroadcast;
    int64_t lastTreasurePoll;
    int lastSensorBand;
    bool sensorPulse;
    bool treasureRequestPending;

    bool postTreasureRPC(const QString& method, const QJsonArray& params);
};

#endif
