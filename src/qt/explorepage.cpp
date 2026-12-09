#include "explorepage.h"

#include "clientmodel.h"
#include "chain.h"
#include "chainparams.h"
#include "chainparamsbase.h"
#include "main.h"
#include "random.h"
#include "util.h"
#include "utilstrencodings.h"
#include "wallet/faucet.h"
#include "walletmodel.h"

#include <QCheckBox>
#include <QClipboard>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QProgressBar>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QVBoxLayout>
#include <QApplication>
#include <cstdlib>

namespace {

QColor TerrainColor(Explore::TerrainType terrain)
{
    switch (terrain) {
    case Explore::GRASS: return QColor(92, 151, 78);
    case Explore::TREE: return QColor(40, 91, 48);
    case Explore::WATER: return QColor(56, 117, 184);
    case Explore::ROCK: return QColor(108, 108, 108);
    case Explore::SAND: return QColor(194, 174, 113);
    case Explore::FLOWER: return QColor(128, 165, 79);
    }
    return QColor(0, 0, 0);
}

QColor PlayerColor(uint8_t index)
{
    static const QRgb colors[] = {
        qRgb(230, 81, 81), qRgb(74, 145, 226), qRgb(217, 153, 55),
        qRgb(182, 91, 202), qRgb(63, 180, 160), qRgb(224, 111, 158),
        qRgb(176, 190, 80), qRgb(105, 117, 216), qRgb(220, 111, 54),
        qRgb(81, 170, 99), qRgb(152, 114, 78), qRgb(107, 171, 192)
    };
    return QColor(colors[index % (sizeof(colors) / sizeof(colors[0]))]);
}

QString ShortId(const uint256& id)
{
    return QString::fromStdString(id.GetHex().substr(0, 4)).toUpper();
}

QString PlayerName(const Explore::Presence& presence, bool muted)
{
    const uint256 sessionId = Explore::SessionId(presence.sessionPublicKey);
    if (muted || presence.displayName.empty())
        return QString("Anonymous-%1").arg(ShortId(sessionId));
    const QString name = QString::fromUtf8(presence.displayName.c_str());
    return QString("%1 #%2").arg(name, ShortId(sessionId));
}

QColor SensorColor(int band)
{
    switch (band) {
    case Faucet::SENSOR_VERY_WEAK: return QColor(95, 105, 117);
    case Faucet::SENSOR_WEAK: return QColor(67, 117, 184);
    case Faucet::SENSOR_MEDIUM: return QColor(47, 150, 177);
    case Faucet::SENSOR_STRONG: return QColor(82, 166, 93);
    case Faucet::SENSOR_VERY_STRONG: return QColor(210, 156, 49);
    case Faucet::SENSOR_MAXIMUM: return QColor(208, 78, 70);
    default: return QColor(95, 95, 95);
    }
}

static const qint64 MAX_TREASURE_RPC_RESPONSE_BYTES = 4096;

}

ExploreMapWidget::ExploreMapWidget(QWidget *parent) :
    QWidget(parent),
    lastMove(0)
{
    setMinimumSize(640, 384);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_OpaquePaintEvent);
}

void ExploreMapWidget::refresh()
{
    update();
}

void ExploreMapWidget::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, false);
    const Explore::Position local = Explore::GetManager().LocalPosition();
    const int cell = qMax(1, qMin(width() / 40, height() / 24));
    const int columns = width() / cell;
    const int rows = height() / cell;
    const int startX = local.x - columns / 2;
    const int startY = local.y - rows / 2;
    const int originX = (width() - columns * cell) / 2;
    const int originY = (height() - rows * cell) / 2;

    for (int y = 0; y < rows; ++y) {
        for (int x = 0; x < columns; ++x) {
            painter.fillRect(originX + x * cell, originY + y * cell, cell, cell,
                TerrainColor(Explore::TerrainAt(Explore::NetworkIdentifier(), startX + x, startY + y)));
        }
    }

    const std::vector<Explore::NearbyPlayer> players = Explore::GetManager().Nearby(GetTime());
    const Explore::Settings settings = Explore::GetManager().GetSettings();
    const QFont nameFont = painter.font();
    for (size_t i = 0; i < players.size(); ++i) {
        const Explore::Presence& presence = players[i].presence;
        const int px = presence.x - startX;
        const int py = presence.y - startY;
        if (px >= 0 && py >= 0 && px < columns && py < rows) {
            const int left = originX + px * cell;
            const int top = originY + py * cell;
            painter.fillRect(left + cell / 4, top + cell / 4,
                             qMax(2, cell / 2), qMax(2, cell / 2),
                             PlayerColor(presence.appearanceColor));
            painter.setFont(nameFont);
            painter.setPen(Qt::black);
            const uint256 sessionId = Explore::SessionId(presence.sessionPublicKey);
            painter.drawText(left - 40, top - 4, 140, 18, Qt::AlignLeft,
                             PlayerName(presence, settings.muted.count(sessionId) != 0));
        } else {
            const int dx = presence.x - local.x;
            const int dy = presence.y - local.y;
            const int64_t absDx = llabs((int64_t)dx);
            const int64_t absDy = llabs((int64_t)dy);
            int edgeX = originX + columns * cell / 2;
            int edgeY = originY + rows * cell / 2;
            if (absDx * rows > absDy * columns)
                edgeX = dx < 0 ? originX + 2 : originX + columns * cell - 2;
            else
                edgeY = dy < 0 ? originY + 2 : originY + rows * cell - 2;
            painter.setPen(PlayerColor(presence.appearanceColor));
            const QString direction = absDx > absDy
                ? (dx < 0 ? QString::fromUtf8("\xe2\x86\x90") : QString::fromUtf8("\xe2\x86\x92"))
                : (dy < 0 ? QString::fromUtf8("\xe2\x86\x91") : QString::fromUtf8("\xe2\x86\x93"));
            painter.drawText(edgeX - 40, edgeY - 5, 120, 20, Qt::AlignCenter,
                             QString("%1 %2").arg(direction).arg(absDx + absDy));
        }
    }

    const int centerX = originX + (columns / 2) * cell;
    const int centerY = originY + (rows / 2) * cell;
    const uint256 localSessionId = Explore::GetManager().LocalSessionId();
    QString localName = settings.publishName
        ? QString::fromUtf8(settings.displayName.c_str())
        : QString("Anonymous-%1").arg(ShortId(localSessionId));
    if (settings.publishName)
        localName += QString(" #%1").arg(ShortId(localSessionId));
    painter.setPen(Qt::black);
    painter.drawText(centerX - 40, centerY - 4, 140, 18, Qt::AlignLeft, localName);
    painter.setPen(Qt::black);
    painter.setBrush(QColor(48, 190, 91));
    painter.drawEllipse(centerX + cell / 4, centerY + cell / 4,
                        qMax(2, cell / 2), qMax(2, cell / 2));
}

void ExploreMapWidget::keyPressEvent(QKeyEvent *event)
{
    int dx = 0, dy = 0;
    switch (event->key()) {
    case Qt::Key_Up:
    case Qt::Key_W: dy = -1; break;
    case Qt::Key_Down:
    case Qt::Key_S: dy = 1; break;
    case Qt::Key_Left:
    case Qt::Key_A: dx = -1; break;
    case Qt::Key_Right:
    case Qt::Key_D: dx = 1; break;
    default:
        QWidget::keyPressEvent(event);
        return;
    }
    if (event->isAutoRepeat())
        return;
    const int64_t now = GetTimeMicros();
    if (lastMove != 0 && now - lastMove < 100000)
        return;
    lastMove = now;
    Explore::Position position;
    if (Explore::GetManager().MoveLocal(dx, dy, position)) {
        Q_EMIT positionChanged(position.x, position.y);
        Explore::BroadcastLocalPresence();
        update();
    }
}

ExplorePage::ExplorePage(QWidget *parent) :
    QWidget(parent),
    mapWidget(new ExploreMapWidget(this)),
    positionLabel(new QLabel(this)),
    chunkLabel(new QLabel(this)),
    terrainLabel(new QLabel(this)),
    networkLabel(new QLabel(this)),
    sensorLabel(new QLabel(tr("No treasure sensor data"), this)),
    sensorProgress(new QProgressBar(this)),
    roundLabel(new QLabel(tr("No active treasure round"), this)),
    faucetLabel(new QLabel(tr("Faucet status: connect to an enabled Faucet node"), this)),
    playersList(new QListWidget(this)),
    nameEdit(new QLineEdit(this)),
    publishName(new QCheckBox(tr("Publish display name"), this)),
    showPlayers(new QCheckBox(tr("Show other players"), this)),
    sensorSound(new QCheckBox(tr("Sensor sound"), this)),
    reduceMotion(new QCheckBox(tr("Reduce sensor motion"), this)),
    faucetEndpoint(new QLineEdit(this)),
    faucetUser(new QLineEdit(this)),
    faucetPassword(new QLineEdit(this)),
    receivingAddress(new QLineEdit(this)),
    treasureId(new QLineEdit(this)),
    network(new QNetworkAccessManager(this)),
    refreshTimer(new QTimer(this)),
    clientModel(0),
    walletModel(0),
    lastBroadcast(0),
    lastTreasurePoll(0),
    lastSensorBand(-1),
    sensorPulse(false),
    treasureRequestPending(false)
{
    Explore::Initialize();
    const Explore::Settings settings = Explore::GetManager().GetSettings();
    nameEdit->setText(QString::fromUtf8(settings.displayName.c_str()));
    nameEdit->setReadOnly(true);
    publishName->setChecked(settings.publishName);
    showPlayers->setChecked(settings.showPlayers);
    sensorSound->setChecked(settings.soundEnabled);
    reduceMotion->setChecked(settings.reduceMotion);
    faucetEndpoint->setText(QString::fromStdString(GetArg("-fauceturl",
        strprintf("http://127.0.0.1:%d", BaseParams().RPCPort()))));
    faucetPassword->setEchoMode(QLineEdit::Password);
    playersList->setContextMenuPolicy(Qt::CustomContextMenu);

    QVBoxLayout *root = new QVBoxLayout(this);
    QHBoxLayout *content = new QHBoxLayout();
    QVBoxLayout *left = new QVBoxLayout();
    QHBoxLayout *coordinate = new QHBoxLayout();
    coordinate->addWidget(positionLabel);
    coordinate->addWidget(chunkLabel);
    coordinate->addStretch();
    QPushButton *copyCoordinates = new QPushButton(tr("Copy coordinates"), this);
    QPushButton *spawn = new QPushButton(tr("Return to spawn"), this);
    spawn->setAutoRepeat(true);
    spawn->setAutoRepeatInterval(200);
    QPushButton *bookmark = new QPushButton(tr("Bookmark position"), this);
    coordinate->addWidget(copyCoordinates);
    coordinate->addWidget(bookmark);
    coordinate->addWidget(spawn);
    left->addLayout(coordinate);
    left->addWidget(terrainLabel);
    left->addWidget(mapWidget, 1);
    content->addLayout(left, 3);

    QVBoxLayout *right = new QVBoxLayout();
    right->addWidget(new QLabel(tr("Nearby players"), this));
    right->addWidget(playersList, 1);
    right->addWidget(new QLabel(tr("Display name"), this));
    QHBoxLayout *nameControls = new QHBoxLayout();
    QPushButton *changeNameButton = new QPushButton(tr("Change name"), this);
    nameControls->addWidget(nameEdit, 1);
    nameControls->addWidget(changeNameButton);
    right->addLayout(nameControls);
    right->addWidget(publishName);
    right->addWidget(showPlayers);
    right->addWidget(sensorSound);
    right->addWidget(reduceMotion);
    QPushButton *bookmarkList = new QPushButton(tr("Manage bookmarks"), this);
    right->addWidget(bookmarkList);
    QFormLayout *treasureForm = new QFormLayout();
    treasureForm->addRow(tr("Faucet RPC"), faucetEndpoint);
    treasureForm->addRow(tr("RPC user"), faucetUser);
    treasureForm->addRow(tr("RPC password"), faucetPassword);
    treasureForm->addRow(tr("Receiving address"), receivingAddress);
    treasureForm->addRow(tr("Treasure ID"), treasureId);
    right->addLayout(treasureForm);
    QPushButton *joinButton = new QPushButton(tr("Join treasure"), this);
    right->addWidget(joinButton);
    content->addLayout(right, 1);
    root->addLayout(content, 1);

    sensorLabel->setMinimumHeight(72);
    sensorLabel->setAlignment(Qt::AlignCenter);
    sensorLabel->setTextFormat(Qt::PlainText);
    sensorProgress->setRange(Faucet::SENSOR_NO_SIGNAL, Faucet::SENSOR_MAXIMUM);
    sensorProgress->setValue(Faucet::SENSOR_NO_SIGNAL);
    sensorProgress->setTextVisible(false);
    positionLabel->setTextFormat(Qt::PlainText);
    chunkLabel->setTextFormat(Qt::PlainText);
    terrainLabel->setTextFormat(Qt::PlainText);
    networkLabel->setTextFormat(Qt::PlainText);
    roundLabel->setTextFormat(Qt::PlainText);
    faucetLabel->setTextFormat(Qt::PlainText);
    sensorLabel->setStyleSheet("font-size: 18px; font-weight: bold; border: 2px solid #888; padding: 8px;");
    root->addWidget(sensorLabel);
    root->addWidget(sensorProgress);
    root->addWidget(roundLabel);
    root->addWidget(faucetLabel);
    root->addWidget(networkLabel);

    connect(mapWidget, &ExploreMapWidget::positionChanged, this, &ExplorePage::updateStatus);
    connect(changeNameButton, &QPushButton::clicked, this, &ExplorePage::changeName);
    connect(publishName, &QCheckBox::toggled, this, &ExplorePage::toggleName);
    connect(showPlayers, &QCheckBox::toggled, this, &ExplorePage::togglePlayers);
    connect(sensorSound, &QCheckBox::toggled, this, [this](bool checked) {
        Explore::Settings newSettings = Explore::GetManager().GetSettings();
        newSettings.soundEnabled = checked;
        std::string error;
        if (!Explore::GetManager().SetSettings(newSettings, error))
            QMessageBox::warning(this, tr("Unable to save settings"), QString::fromStdString(error));
    });
    connect(reduceMotion, &QCheckBox::toggled, this, [this](bool checked) {
        Explore::Settings newSettings = Explore::GetManager().GetSettings();
        newSettings.reduceMotion = checked;
        std::string error;
        if (!Explore::GetManager().SetSettings(newSettings, error))
            QMessageBox::warning(this, tr("Unable to save settings"), QString::fromStdString(error));
        sensorPulse = false;
        updateStatus();
    });
    connect(copyCoordinates, &QPushButton::clicked, this, [this]() {
        const Explore::Position p = Explore::GetManager().LocalPosition();
        QApplication::clipboard()->setText(QString("%1,%2").arg(p.x).arg(p.y));
    });
    connect(spawn, &QPushButton::clicked, this, [this]() {
        Explore::Position p;
        if (Explore::GetManager().MoveTowardSpawn(p)) {
            Explore::BroadcastLocalPresence();
            faucetLabel->setText(tr("Moved one step toward spawn."));
        } else {
            faucetLabel->setText(tr("No safe step toward spawn is available nearby."));
        }
        updateStatus();
    });
    connect(bookmark, &QPushButton::clicked, this, &ExplorePage::addBookmark);
    connect(joinButton, &QPushButton::clicked, this, &ExplorePage::joinTreasure);
    connect(bookmarkList, &QPushButton::clicked, this, [this]() {
        const std::vector<Explore::Position> bookmarks = Explore::GetManager().GetSettings().bookmarks;
        QDialog dialog(this);
        dialog.setWindowTitle(tr("Explore bookmarks"));
        QVBoxLayout *layout = new QVBoxLayout(&dialog);
        QListWidget *list = new QListWidget(&dialog);
        for (size_t i = 0; i < bookmarks.size(); ++i)
            list->addItem(QString("%1: %2, %3").arg(i + 1)
                .arg(bookmarks[i].x).arg(bookmarks[i].y));
        layout->addWidget(list);
        QHBoxLayout *controls = new QHBoxLayout();
        QPushButton *remove = new QPushButton(tr("Remove selected"), &dialog);
        QPushButton *close = new QPushButton(tr("Close"), &dialog);
        controls->addWidget(remove);
        controls->addStretch();
        controls->addWidget(close);
        layout->addLayout(controls);
        connect(close, &QPushButton::clicked, &dialog, &QDialog::accept);
        connect(remove, &QPushButton::clicked, &dialog, [this, list]() {
            const int index = list->currentRow();
            if (index < 0)
                return;
            std::string error;
            if (!Explore::GetManager().RemoveBookmark((size_t)index, error)) {
                QMessageBox::warning(this, tr("Bookmark not removed"),
                                     QString::fromStdString(error));
                return;
            }
            delete list->takeItem(index);
            for (int i = 0; i < list->count(); ++i)
                list->item(i)->setText(QString("%1: %2")
                    .arg(i + 1).arg(list->item(i)->text().section(": ", 1)));
        });
        dialog.exec();
    });
    connect(playersList, &QListWidget::customContextMenuRequested,
            this, &ExplorePage::showPlayerMenu);
    connect(refreshTimer, &QTimer::timeout, this, &ExplorePage::updateStatus);
    refreshTimer->start(1000);
    updateStatus();
    mapWidget->setFocus();
}

void ExplorePage::setClientModel(ClientModel *model)
{
    clientModel = model;
    updateStatus();
}

void ExplorePage::setWalletModel(WalletModel *model)
{
    walletModel = model;
}

void ExplorePage::updateStatus()
{
    const int64_t now = GetTime();
    if (now - lastBroadcast >= 5) {
        Explore::BroadcastLocalPresence();
        lastBroadcast = now;
    }
    if (now - lastTreasurePoll >= 5) {
        lastTreasurePoll = now;
        refreshTreasure();
    }
    const Explore::Position local = Explore::GetManager().LocalPosition();
    positionLabel->setText(tr("X: %1  Y: %2").arg(local.x).arg(local.y));
    chunkLabel->setText(tr("Chunk: %1, %2")
        .arg(Explore::ChunkCoordinate(local.x)).arg(Explore::ChunkCoordinate(local.y)));
    terrainLabel->setText(tr("Terrain: %1")
        .arg(Explore::TerrainName(Explore::TerrainAt(Explore::NetworkIdentifier(), local.x, local.y))));
    const int peers = clientModel ? clientModel->getNumConnections() : 0;
    networkLabel->setText(tr("Peers: %1 | Online players: %2")
        .arg(peers).arg((qulonglong)(Explore::GetManager().OnlineCount(GetTime()) + 1)));

    const std::vector<Explore::NearbyPlayer> nearby = Explore::GetManager().Nearby(GetTime());
    playersList->clear();
    for (size_t i = 0; i < nearby.size(); ++i) {
        const uint256 sessionId = Explore::SessionId(nearby[i].presence.sessionPublicKey);
        const QString label = PlayerName(nearby[i].presence,
            Explore::GetManager().GetSettings().muted.count(sessionId) != 0) +
            (nearby[i].online ? QString() : tr(" (away)"));
        QListWidgetItem *item = new QListWidgetItem(label, playersList);
        item->setData(Qt::UserRole, QString::fromStdString(
            Explore::SessionId(nearby[i].presence.sessionPublicKey).GetHex()));
    }
    mapWidget->refresh();
    sensorPulse = !sensorPulse;
    const Explore::Settings settings = Explore::GetManager().GetSettings();
    const bool pulse = !settings.reduceMotion && sensorPulse &&
        lastSensorBand > Faucet::SENSOR_NO_SIGNAL;
    sensorLabel->setStyleSheet(QString("font-size: 18px; font-weight: bold; border: %1px solid %2; padding: 8px;")
        .arg(pulse ? 4 : 2).arg(SensorColor(lastSensorBand).name()));
    sensorProgress->setValue(
    qMax(static_cast<int>(Faucet::SENSOR_NO_SIGNAL), lastSensorBand));
    sensorProgress->setStyleSheet(QString("QProgressBar::chunk { background-color: %1; }")
        .arg(SensorColor(lastSensorBand).name()));
    std::string error;
    if (Explore::GetManager().LastError(error))
        faucetLabel->setText(tr("Explore warning: %1").arg(QString::fromStdString(error)));
}

void ExplorePage::changeName()
{
    bool ok = false;
    const QString value = QInputDialog::getText(this, tr("Explore display name"),
        tr("Choose a name (up to 16 Unicode characters, 48 UTF-8 bytes):"),
        QLineEdit::Normal, nameEdit->text(), &ok);
    if (!ok)
        return;
    const QByteArray utf8 = value.toUtf8();
    const std::string newName(utf8.constData(), (size_t)utf8.size());
    if (!Explore::ValidateDisplayName(newName)) {
        QMessageBox::warning(this, tr("Invalid name"),
            tr("The name must be valid UTF-8, non-empty, at most 16 characters and 48 bytes, and contain no control characters, URLs, or markup."));
        return;
    }
    Explore::Settings settings = Explore::GetManager().GetSettings();
    settings.displayName = newName;
    std::string error;
    if (!Explore::GetManager().SetSettings(settings, error)) {
        QMessageBox::warning(this, tr("Unable to save name"), QString::fromStdString(error));
        return;
    }
    nameEdit->setText(value);
    Explore::BroadcastLocalPresence();
}

void ExplorePage::toggleName(bool checked)
{
    Explore::Settings settings = Explore::GetManager().GetSettings();
    settings.publishName = checked;
    std::string error;
    if (!Explore::GetManager().SetSettings(settings, error))
        QMessageBox::warning(this, tr("Unable to save settings"), QString::fromStdString(error));
    else
        Explore::BroadcastLocalPresence();
}

void ExplorePage::togglePlayers(bool checked)
{
    Explore::Settings settings = Explore::GetManager().GetSettings();
    settings.showPlayers = checked;
    std::string error;
    if (!Explore::GetManager().SetSettings(settings, error))
        QMessageBox::warning(this, tr("Unable to save settings"), QString::fromStdString(error));
    updateStatus();
}

void ExplorePage::addBookmark()
{
    std::string error;
    if (!Explore::GetManager().AddBookmark(Explore::GetManager().LocalPosition(), error))
        QMessageBox::warning(this, tr("Bookmark not saved"), QString::fromStdString(error));
}

void ExplorePage::showPlayerMenu(const QPoint& pos)
{
    QListWidgetItem *item = playersList->itemAt(pos);
    if (!item)
        return;
    const QString idText = item->data(Qt::UserRole).toString();
    const uint256 id = uint256S(idText.toStdString());
    QMenu menu(this);
    QAction *hide = menu.addAction(tr("Hide player"));
    QAction *mute = menu.addAction(tr("Mute display name"));
    QAction *copy = menu.addAction(tr("Copy report ID"));
    QAction *selected = menu.exec(playersList->viewport()->mapToGlobal(pos));
    Explore::Settings settings = Explore::GetManager().GetSettings();
    if (selected == hide)
        settings.blocked.insert(id);
    else if (selected == mute)
        settings.muted.insert(id);
    else if (selected == copy)
        QApplication::clipboard()->setText(idText);
    if (selected == hide || selected == mute) {
        std::string error;
        if (!Explore::GetManager().SetSettings(settings, error))
            QMessageBox::warning(this, tr("Unable to save settings"), QString::fromStdString(error));
        updateStatus();
    }
}

bool ExplorePage::postTreasureRPC(const QString& method, const QJsonArray& params)
{
    if (treasureRequestPending)
        return false;
    const QUrl endpoint(faucetEndpoint->text().trimmed());
    const QString host = endpoint.host().toLower();
    QHostAddress parsedHost;
    const bool loopback = host == "localhost" ||
        (parsedHost.setAddress(host) && parsedHost.isLoopback());
    if (!endpoint.isValid() || endpoint.scheme().isEmpty() ||
        !endpoint.userInfo().isEmpty() ||
        (endpoint.scheme().toLower() != "https" &&
         !(endpoint.scheme().toLower() == "http" && loopback))) {
        faucetLabel->setText(tr("Use HTTPS for remote Faucet servers. HTTP is allowed only for localhost."));
        return false;
    }
    QJsonObject requestObject;
    requestObject.insert("jsonrpc", "1.0");
    requestObject.insert("id", "explore");
    requestObject.insert("method", method);
    requestObject.insert("params", params);
    QNetworkRequest request(endpoint);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    request.setAttribute(QNetworkRequest::FollowRedirectsAttribute, false);
    const QByteArray credentials = (faucetUser->text() + ":" +
        faucetPassword->text()).toUtf8().toBase64();
    request.setRawHeader("Authorization", "Basic " + credentials);
    QNetworkReply *reply = network->post(request,
        QJsonDocument(requestObject).toJson(QJsonDocument::Compact));
    treasureRequestPending = true;
    connect(reply, &QNetworkReply::finished, this, [this, reply, method]() {
        treasureRequestPending = false;
        const QByteArray body = reply->read(MAX_TREASURE_RPC_RESPONSE_BYTES + 1);
        const QNetworkReply::NetworkError networkError = reply->error();
        const QString networkErrorText = reply->errorString();
        reply->deleteLater();
        if (body.size() > MAX_TREASURE_RPC_RESPONSE_BYTES) {
            faucetLabel->setText(tr("Faucet response exceeded the size limit."));
            return;
        }
        if (networkError != QNetworkReply::NoError) {
            faucetLabel->setText(tr("Faucet request failed: %1").arg(networkErrorText));
            return;
        }
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            faucetLabel->setText(tr("Faucet returned an invalid response."));
            return;
        }
        const QJsonObject response = document.object();
        const QJsonValue rpcError = response.value("error");
        if (!rpcError.isNull() && rpcError.isObject()) {
            const QString message = rpcError.toObject().value("message").toString();
            faucetLabel->setText(message.isEmpty()
                ? tr("Faucet rejected the request.") : message);
            return;
        }
        const QJsonValue resultValue = response.value("result");
        if (!resultValue.isObject()) {
            faucetLabel->setText(tr("Faucet returned an invalid result."));
            return;
        }
        const QJsonObject result = resultValue.toObject();
        if (method == "treasurestatus") {
            QStringList participantNames;
            const QJsonArray participants = result.value("participant_list").toArray();
            for (int i = 0; i < participants.size(); ++i) {
                const QJsonObject participant = participants.at(i).toObject();
                participantNames.append(QString("%1 #%2")
                    .arg(participant.value("display_name").toString(),
                         participant.value("session_id").toString()));
            }
            QString roundStatus = tr("Treasure %1 | %2 | %3 participants | %4 seconds | radius %5 | next expansion in %6 blocks")
                .arg(result.value("treasure_id").toString(),
                     result.value("status").toString())
                .arg(result.value("participants").toInt())
                .arg(result.value("remaining_seconds").toInt())
                .arg((qint64)result.value("reception_radius").toDouble())
                .arg((qint64)result.value("next_expansion_blocks").toDouble());
            if (!participantNames.isEmpty())
                roundStatus += tr(" | Players: %1").arg(participantNames.join(", "));
            if (result.contains("winner_display_name"))
                roundStatus += tr(" | Winner: %1 #%2")
                    .arg(result.value("winner_display_name").toString(),
                         result.value("winner_session_id").toString());
            roundLabel->setText(roundStatus);
            const QString paymentError = result.value("payment_error").toString();
            faucetLabel->setText(paymentError.isEmpty()
                ? tr("Faucet connected | reward %1 | txid %2")
                    .arg(result.value("reward").toString(), result.value("txid").toString())
                : paymentError);

            const std::string id = treasureId->text().trimmed().toStdString();
            const std::string sessionId = Explore::GetManager().LocalSessionId().GetHex();
            const std::string nonce = GetRandHash().GetHex();
            const int64_t requestTime = GetTime();
            const uint256 sensorHash = Faucet::TreasureSensorHash(id, sessionId,
                                                                  nonce, requestTime);
            std::vector<unsigned char> signature;
            if (Explore::GetManager().SignLocalHash(sensorHash, signature)) {
                QJsonArray sensorParams;
                sensorParams.append(QString::fromStdString(id));
                sensorParams.append(QString::fromStdString(sessionId));
                sensorParams.append(QString::fromStdString(nonce));
                sensorParams.append((double)requestTime);
                sensorParams.append(QString::fromStdString(
                    EncodeBase64(&signature[0], signature.size())));
                postTreasureRPC("treasuresensor", sensorParams);
            }
        } else if (method == "treasuresensor") {
            const int band = result.value("band").toInt(Faucet::SENSOR_NO_SIGNAL);
            const QString bandName = result.value("sensor_band").toString();
            sensorLabel->setText(tr("TREASURE SENSOR\n%1").arg(bandName));
            sensorLabel->setStyleSheet(QString("font-size: 18px; font-weight: bold; border: 3px solid %1; padding: 8px;")
                .arg(SensorColor(band).name()));
            sensorProgress->setValue(band);
            sensorProgress->setStyleSheet(QString("QProgressBar::chunk { background-color: %1; }")
                .arg(SensorColor(band).name()));
            const Explore::Settings settings = Explore::GetManager().GetSettings();
            if (lastSensorBand >= 0 && lastSensorBand != band && settings.soundEnabled)
                QApplication::beep();
            lastSensorBand = band;
        } else {
            faucetLabel->setText(tr("Treasure request accepted."));
            refreshTreasure();
        }
    });
    return true;
}

void ExplorePage::refreshTreasure()
{
    const QString id = treasureId->text().trimmed();
    if (id.isEmpty() || treasureRequestPending)
        return;
    QJsonArray params;
    params.append(id);
    postTreasureRPC("treasurestatus", params);
}

void ExplorePage::joinTreasure()
{
    const QString id = treasureId->text().trimmed();
    const QString address = receivingAddress->text().trimmed();
    if (!walletModel || !walletModel->validateAddress(address) || id.isEmpty()) {
        faucetLabel->setText(tr("Enter a Treasure ID and a valid receiving address controlled by this wallet."));
        return;
    }
    const std::string networkName = Params().NetworkIDString();
    const std::string sessionId = Explore::GetManager().LocalSessionId().GetHex();
    const std::string nonce = GetRandHash().GetHex();
    const int64_t requestTime = GetTime();
    const uint256 joinHash = Faucet::TreasureJoinHash(id.toStdString(), networkName,
        sessionId, address.toStdString(), nonce, requestTime);
    std::vector<unsigned char> walletSignature, sessionSignature;
    if (!walletModel->signFaucetClaim(address, joinHash, walletSignature)) {
        faucetLabel->setText(tr("The wallet could not sign this Treasure request. Unlock it and choose an address with its private key."));
        return;
    }
    if (!Explore::GetManager().SignLocalHash(joinHash, sessionSignature)) {
        faucetLabel->setText(tr("The Explore session could not sign this Treasure request."));
        return;
    }
    QJsonArray params;
    params.append(id);
    params.append(QString::fromStdString(networkName));
    params.append(QString::fromStdString(sessionId));
    params.append(address);
    params.append(QString::fromStdString(nonce));
    params.append((double)requestTime);
    params.append(QString::fromStdString(
        EncodeBase64(&walletSignature[0], walletSignature.size())));
    params.append(QString::fromStdString(
        EncodeBase64(&sessionSignature[0], sessionSignature.size())));
    postTreasureRPC("treasurejoin", params);
}
