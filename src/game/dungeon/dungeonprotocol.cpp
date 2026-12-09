#include "game/dungeon/dungeonprotocol.h"

namespace Dungeon {

RoomRequest::RoomRequest() : protocolVersion(PROTOCOL_VERSION)
{
}

Snapshot::Snapshot() :
    protocolVersion(PROTOCOL_VERSION),
    stage(1),
    gameTick(0),
    anchorBlockHeight(0),
    assignedPlayerId(2),
    connectedMask(1),
    enemyAliveMask((1U << ENEMY_COUNT) - 1),
    collectedCoins(0),
    sharedScore(0)
{
    playerHitPoints[0] = 3;
    playerHitPoints[1] = 3;
    invulnerability[0] = 0;
    invulnerability[1] = 0;
}

}
