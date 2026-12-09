#ifndef SATOSHE_GAME_DUNGEON_DUNGEONSTATE_H
#define SATOSHE_GAME_DUNGEON_DUNGEONSTATE_H

#include "game/dungeon/dungeonmap.h"

#include <stdint.h>
#include <deque>
#include <set>
#include <vector>

namespace Dungeon {

enum InputType {
    INPUT_MOVE_UP = 1,
    INPUT_MOVE_DOWN = 2,
    INPUT_MOVE_LEFT = 3,
    INPUT_MOVE_RIGHT = 4,
    INPUT_ATTACK = 5,
    INPUT_READY = 6,
    INPUT_LEAVE = 7
};

struct Input
{
    uint32_t protocolVersion;
    uint256 networkId;
    uint256 roomId;
    uint32_t stage;
    uint256 mapHash;
    uint256 anchorBlockHash;
    uint8_t playerId;
    uint8_t type;
    uint64_t sequence;
    uint64_t targetTick;
    uint256 messageHash;

    Input();
    ADD_SERIALIZE_METHODS;
    template <typename Stream, typename Operation>
    inline void SerializationOp(Stream& s, Operation ser_action, int nType, int nVersion)
    {
        READWRITE(protocolVersion);
        READWRITE(networkId);
        READWRITE(roomId);
        READWRITE(stage);
        READWRITE(mapHash);
        READWRITE(anchorBlockHash);
        READWRITE(playerId);
        READWRITE(type);
        READWRITE(sequence);
        READWRITE(targetTick);
        READWRITE(messageHash);
    }
};

uint256 ComputeInputHash(const Input& input);
bool IsValidInputType(uint8_t type);
bool IsInputTickWithinWindow(uint64_t currentTick, uint64_t targetTick);

struct PlayerState
{
    Position position;
    uint8_t hitPoints;
    uint8_t invulnerabilityTicks;
    bool connected;

    PlayerState();
};

struct EnemyState
{
    Position position;
    bool alive;

    EnemyState();
};

class State
{
public:
    State();
    void Reset(const Map& map, uint32_t scoreIn = 0);
    void AdvanceTick(const std::vector<Input>& inputs);
    bool ApplyInput(const Input& input);
    bool Restore(uint64_t tick, const Position playerPositions[2],
                 const uint8_t playerHitPoints[2], const uint8_t invulnerability[2],
                 uint8_t connectedMask, const Position enemyPositions[ENEMY_COUNT],
                 uint8_t enemyAliveMask, uint8_t collectedCoins, uint32_t score);
    void SetPlayerConnected(uint8_t playerId, bool connected);
    uint64_t Tick() const;
    uint32_t Stage() const;
    uint32_t Score() const;
    bool IsComplete() const;
    const Map& GetMap() const;
    const PlayerState& GetPlayer(uint8_t playerId) const;
    const EnemyState& GetEnemy(unsigned int index) const;
    uint8_t CollectedCoins() const;
    uint256 StateHash() const;

private:
    Map map;
    PlayerState players[2];
    EnemyState enemies[ENEMY_COUNT];
    uint64_t tick;
    uint32_t score;
    uint8_t collectedCoins;
    bool complete;
    std::set<uint256> seenInputs;
    std::deque<uint256> recentInputs;

    void CollectCoins();
    void MoveEnemies();
    void DamagePlayer(uint8_t playerId);
    void ApplyMovement(uint8_t playerId, int dx, int dy);
    void ApplyAttack(uint8_t playerId);
};

}

#endif
