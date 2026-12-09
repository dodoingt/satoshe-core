#include "dungeonpage.h"

#include "clientmodel.h"
#include "game/dungeon/dungeonmanager.h"

#include <QDateTime>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

DungeonPage::DungeonPage(QWidget *parent) :
    QWidget(parent),
    clientModel(0),
    statusLabel(new QLabel(this)),
    hashLabel(new QLabel(this)),
    gameTimer(new QTimer(this)),
    lastAutoRepeatMs(0)
{
    setFocusPolicy(Qt::StrongFocus);
    QVBoxLayout *layout = new QVBoxLayout(this);
    QHBoxLayout *controls = new QHBoxLayout();
    QPushButton *createButton = new QPushButton(tr("Create room"), this);
    QPushButton *joinButton = new QPushButton(tr("Join"), this);
    QPushButton *leaveButton = new QPushButton(tr("Leave"), this);
    QPushButton *regenerateButton = new QPushButton(tr("Regenerate"), this);
    createButton->setFocusPolicy(Qt::NoFocus);
    joinButton->setFocusPolicy(Qt::NoFocus);
    leaveButton->setFocusPolicy(Qt::NoFocus);
    regenerateButton->setFocusPolicy(Qt::NoFocus);
    controls->addWidget(createButton);
    controls->addWidget(joinButton);
    controls->addWidget(leaveButton);
    controls->addWidget(regenerateButton);
    controls->addStretch();
    layout->addLayout(controls);
    layout->addWidget(statusLabel);
    layout->addWidget(hashLabel);

    connect(createButton, &QPushButton::clicked, this, []() {
        Dungeon::CreateRoom();
    });
    connect(joinButton, &QPushButton::clicked, this, []() {
        Dungeon::RequestRoom();
    });
    connect(leaveButton, &QPushButton::clicked, this, []() {
        Dungeon::LeaveRoom();
    });
    connect(regenerateButton, &QPushButton::clicked, this, []() {
        Dungeon::Regenerate();
    });
    connect(gameTimer, &QTimer::timeout, this, [this]() {
        Dungeon::AdvanceGameTick();
        updateStatus();
        update();
    });
    gameTimer->start(250);
    setFocus();
    updateStatus();
}

void DungeonPage::setClientModel(ClientModel *model)
{
    clientModel = model;
    updateStatus();
}

void DungeonPage::keyPressEvent(QKeyEvent *event)
{
    uint8_t input = 0;
    switch (event->key()) {
    case Qt::Key_Up:
    case Qt::Key_W:
        input = Dungeon::INPUT_MOVE_UP;
        break;
    case Qt::Key_Down:
    case Qt::Key_S:
        input = Dungeon::INPUT_MOVE_DOWN;
        break;
    case Qt::Key_Left:
    case Qt::Key_A:
        input = Dungeon::INPUT_MOVE_LEFT;
        break;
    case Qt::Key_Right:
    case Qt::Key_D:
        input = Dungeon::INPUT_MOVE_RIGHT;
        break;
    case Qt::Key_Space:
        input = Dungeon::INPUT_ATTACK;
        break;
    default:
        QWidget::keyPressEvent(event);
        return;
    }

    qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (event->isAutoRepeat() && now - lastAutoRepeatMs < 100) {
        event->accept();
        return;
    }
    if (event->isAutoRepeat())
        lastAutoRepeatMs = now;
    Dungeon::SubmitInput(input);
    update();
    event->accept();
}

void DungeonPage::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.fillRect(rect(), QColor(38, 38, 38));

    Dungeon::State state = Dungeon::GetManager().GetState();
    const Dungeon::Map& map = state.GetMap();
    int availableHeight = height() - 112;
    int cellSize = qMax(1, qMin((width() - 20) / (int)Dungeon::MAP_WIDTH,
                                availableHeight / (int)Dungeon::MAP_HEIGHT));
    int mapWidth = cellSize * Dungeon::MAP_WIDTH;
    int mapHeight = cellSize * Dungeon::MAP_HEIGHT;
    int left = (width() - mapWidth) / 2;
    int top = 100;

    for (uint32_t y = 0; y < Dungeon::MAP_HEIGHT; ++y) {
        for (uint32_t x = 0; x < Dungeon::MAP_WIDTH; ++x) {
            QColor color = map.IsFloor(x, y) ? QColor(205, 205, 205) : QColor(65, 65, 65);
            painter.fillRect(left + x * cellSize, top + y * cellSize,
                             cellSize, cellSize, color);
        }
    }

    painter.fillRect(left + map.goal.x * cellSize, top + map.goal.y * cellSize,
                     cellSize, cellSize, QColor(45, 190, 75));
    uint8_t coins = state.CollectedCoins();
    for (unsigned int i = 0; i < Dungeon::COIN_COUNT; ++i) {
        if ((coins & (1U << i)) == 0) {
            const Dungeon::Position& coin = map.coins[i];
            painter.fillRect(left + coin.x * cellSize + cellSize / 4,
                             top + coin.y * cellSize + cellSize / 4,
                             qMax(1, cellSize / 2), qMax(1, cellSize / 2),
                             QColor(255, 215, 0));
        }
    }
    for (unsigned int i = 0; i < Dungeon::ENEMY_COUNT; ++i) {
        const Dungeon::EnemyState& enemy = state.GetEnemy(i);
        if (enemy.alive)
            painter.fillRect(left + enemy.position.x * cellSize + cellSize / 5,
                             top + enemy.position.y * cellSize + cellSize / 5,
                             qMax(1, cellSize * 3 / 5), qMax(1, cellSize * 3 / 5),
                             QColor(160, 70, 190));
    }
    const QColor playerColors[2] = {QColor(225, 55, 55), QColor(55, 105, 235)};
    for (uint8_t playerId = 1; playerId <= 2; ++playerId) {
        const Dungeon::PlayerState& player = state.GetPlayer(playerId);
        if (!player.connected && playerId == 2)
            continue;
        painter.fillRect(left + player.position.x * cellSize + cellSize / 8,
                         top + player.position.y * cellSize + cellSize / 8,
                         qMax(1, cellSize * 3 / 4), qMax(1, cellSize * 3 / 4),
                         playerColors[playerId - 1]);
    }
}

void DungeonPage::updateStatus()
{
    Dungeon::Status status = Dungeon::GetManager().GetStatus();
    Dungeon::State state = Dungeon::GetManager().GetState();
    int peers = clientModel ? clientModel->getNumConnections() : 0;
    QString role;
    switch (status.role) {
    case Dungeon::ROOM_HOST: role = tr("Host"); break;
    case Dungeon::ROOM_CLIENT_WAITING: role = tr("Searching"); break;
    case Dungeon::ROOM_CLIENT: role = tr("Connected"); break;
    case Dungeon::ROOM_HOST_DISCONNECTED: role = tr("Host disconnected"); break;
    default: role = tr("Not in a room"); break;
    }
    statusLabel->setText(tr("Stage %1 | Score %2 | Seed %3 | Peers %4 | Player %5 | P1 HP %7 | P2 HP %8 | %6")
        .arg(status.stage)
        .arg(status.score)
        .arg(QString::fromStdString(status.seed.ToString().substr(0, 12)))
        .arg(peers)
        .arg(status.playerId)
        .arg(status.connectionState.empty() ? role :
             role + QString(" - ") + QString::fromStdString(status.connectionState))
        .arg(state.GetPlayer(1).hitPoints)
        .arg(state.GetPlayer(2).hitPoints));
    hashLabel->setText(tr("State: %1 | Map: %2")
        .arg(QString::fromStdString(status.stateHash.ToString().substr(0, 16)))
        .arg(QString::fromStdString(status.mapHash.ToString().substr(0, 16))));
    std::string error;
    if (Dungeon::GetManager().LastError(error))
        hashLabel->setText(hashLabel->text() + tr(" | Warning: %1").arg(QString::fromStdString(error)));
}
