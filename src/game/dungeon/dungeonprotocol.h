#ifndef SATOSHE_GAME_DUNGEON_DUNGEONPROTOCOL_H
#define SATOSHE_GAME_DUNGEON_DUNGEONPROTOCOL_H

#include "game/dungeon/dungeonstate.h"

namespace Dungeon {

static const unsigned int MAX_P2P_MESSAGE_SIZE = 1024;
static const unsigned int ROOM_REQUEST_MESSAGE_SIZE = 100;
static const unsigned int INPUT_MESSAGE_SIZE = 186;
static const unsigned int STATE_MESSAGE_SIZE = 202;
static const unsigned int MAX_INPUTS_PER_SECOND = 10;

struct RoomRequest
{
    uint32_t protocolVersion;
    uint256 networkId;
    uint256 sessionId;
    uint256 roomId;

    RoomRequest();
    ADD_SERIALIZE_METHODS;
    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action, int nType, int nVersion)
    {
        READWRITE(protocolVersion);
        READWRITE(networkId);
        READWRITE(sessionId);
        READWRITE(roomId);
    }
};

struct Snapshot
{
    uint32_t protocolVersion;
    uint256 networkId;
    uint256 roomId;
    uint32_t stage;
    uint64_t gameTick;
    uint32_t anchorBlockHeight;
    uint256 anchorBlockHash;
    uint256 mapHash;
    uint8_t assignedPlayerId;
    Position playerPositions[2];
    uint8_t playerHitPoints[2];
    uint8_t invulnerability[2];
    uint8_t connectedMask;
    Position enemyPositions[ENEMY_COUNT];
    uint8_t enemyAliveMask;
    uint8_t collectedCoins;
    uint32_t sharedScore;
    uint256 stateHash;

    Snapshot();
    ADD_SERIALIZE_METHODS;
    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action, int nType, int nVersion)
    {
        READWRITE(protocolVersion);
        READWRITE(networkId);
        READWRITE(roomId);
        READWRITE(stage);
        READWRITE(gameTick);
        READWRITE(anchorBlockHeight);
        READWRITE(anchorBlockHash);
        READWRITE(mapHash);
        READWRITE(assignedPlayerId);
        for (unsigned int i = 0; i < 2; ++i) {
            READWRITE(playerPositions[i]);
            READWRITE(playerHitPoints[i]);
            READWRITE(invulnerability[i]);
        }
        READWRITE(connectedMask);
        for (unsigned int i = 0; i < ENEMY_COUNT; ++i) {
            READWRITE(enemyPositions[i]);
        }
        READWRITE(enemyAliveMask);
        READWRITE(collectedCoins);
        READWRITE(sharedScore);
        READWRITE(stateHash);
    }
};

}

#endif
