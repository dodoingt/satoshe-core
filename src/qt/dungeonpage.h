#ifndef SATOSHE_QT_DUNGEONPAGE_H
#define SATOSHE_QT_DUNGEONPAGE_H

#include <QWidget>

class ClientModel;
class QLabel;
class QKeyEvent;
class QPaintEvent;
class QTimer;

class DungeonPage : public QWidget
{
    Q_OBJECT

public:
    explicit DungeonPage(QWidget *parent = 0);
    void setClientModel(ClientModel *clientModel);

protected:
    void keyPressEvent(QKeyEvent *event);
    void paintEvent(QPaintEvent *event);

private:
    ClientModel *clientModel;
    QLabel *statusLabel;
    QLabel *hashLabel;
    QTimer *gameTimer;
    qint64 lastAutoRepeatMs;

    void updateStatus();
};

#endif
