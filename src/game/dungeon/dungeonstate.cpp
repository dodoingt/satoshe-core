#include "game/dungeon/dungeonstate.h"

#include "hash.h"
#include "streams.h"

#include <algorithm>
#include <queue>

namespace Dungeon {
namespace {

static const int DX[4] = {0, -1, 0, 1};
static const int DY[4] = {-1, 0, 1, 0};
static const size_t MAX_REMEMBERED_STATE_INPUTS = 4096;

static std::vector<int> DistancesFrom(const Map& map, const Position& start)
{
    std::vector<int> distances(MAP_WIDTH * MAP_HEIGHT, -1);
    std::queue<Position> pending;
    distances[start.y * MAP_WIDTH + start.x] = 0;
    pending.push(start);
    while (!pending.empty()) {
        Position current = pending.front();
        pending.pop();
        for (unsigned int direction = 0; direction < 4; ++direction) {
            int x = (int)current.x + DX[direction];
            int y = (int)current.y + DY[direction];
            if (x < 0 || y < 0 || x >= (int)MAP_WIDTH || y >= (int)MAP_HEIGHT ||
                !map.IsFloor(x, y))
                continue;
            int index = y * MAP_WIDTH + x;
            if (distances[index] >= 0)
                continue;
            distances[index] = distances[current.y * MAP_WIDTH + current.x] + 1;
            pending.push(Position((uint8_t)x, (uint8_t)y));
        }
    }
    return distances;
}

static bool IsEnemyAt(const EnemyState* enemies, const Position& position)
{
    for (unsigned int i = 0; i < ENEMY_COUNT; ++i)
        if (enemies[i].alive && enemies[i].position == position)
            return true;
    return false;
}

static bool IsOtherPlayerAt(const PlayerState* players, uint8_t playerId,
                            const Position& position)
{
    for (uint8_t id = 1; id <= 2; ++id)
        if (id != playerId && players[id - 1].connected &&
            players[id - 1].position == position)
            return true;
    return false;
}

static bool InputLess(const Input& left, const Input& right)
{
    if (left.targetTick != right.targetTick)
        return left.targetTick < right.targetTick;
    if (left.playerId != right.playerId)
        return left.playerId < right.playerId;
    if (left.sequence != right.sequence)
        return left.sequence < right.sequence;
    return left.messageHash < right.messageHash;
}

}

Input::Input() :
    protocolVersion(PROTOCOL_VERSION),
    stage(1),
    playerId(1),
    type(INPUT_READY),
    sequence(0),
    targetTick(0)
{
}

uint256 ComputeInputHash(const Input& input)
{
    CDataStream stream(SER_GETHASH, PROTOCOL_VERSION);
    stream << input.protocolVersion << input.networkId << input.roomId << input.stage
           << input.mapHash << input.anchorBlockHash << input.playerId << input.type
           << input.sequence << input.targetTick;
    return Hash(stream.begin(), stream.end());
}

bool IsValidInputType(uint8_t type)
{
    return type >= INPUT_MOVE_UP && type <= INPUT_LEAVE;
}

bool IsInputTickWithinWindow(uint64_t currentTick, uint64_t targetTick)
{
    if (targetTick > currentTick && targetTick - currentTick > 5)
        return false;
    if (targetTick <= currentTick && currentTick - targetTick >= 10)
        return false;
    return true;
}

PlayerState::PlayerState() : hitPoints(3), invulnerabilityTicks(0), connected(false)
{
}

EnemyState::EnemyState() : alive(true)
{
}

State::State() : tick(0), score(0), collectedCoins(0), complete(false)
{
}

void State::Reset(const Map& mapIn, uint32_t scoreIn)
{
    map = mapIn;
    tick = 0;
    score = scoreIn;
    collectedCoins = 0;
    complete = false;
    seenInputs.clear();
    recentInputs.clear();
    for (unsigned int i = 0; i < 2; ++i) {
        players[i] = PlayerState();
        players[i].position = map.playerStart[i];
        players[i].connected = i == 0;
    }
    for (unsigned int i = 0; i < ENEMY_COUNT; ++i) {
        enemies[i] = EnemyState();
        enemies[i].position = map.enemies[i];
    }
}

bool State::Restore(uint64_t tickIn, const Position playerPositions[2],
                    const uint8_t playerHitPoints[2], const uint8_t invulnerability[2],
                    uint8_t connectedMask, const Position enemyPositions[ENEMY_COUNT],
                    uint8_t enemyAliveMask, uint8_t collectedCoinsIn, uint32_t scoreIn)
{
    for (unsigned int i = 0; i < 2; ++i) {
        if (!map.IsFloor(playerPositions[i].x, playerPositions[i].y) ||
            playerHitPoints[i] == 0 || playerHitPoints[i] > 3 ||
            invulnerability[i] > 2)
            return false;
        if (i == 0 && (connectedMask & 1) == 0)
            return false;
        for (unsigned int j = 0; j < i; ++j)
            if ((connectedMask & (1U << i)) && (connectedMask & (1U << j)) &&
                playerPositions[i] == playerPositions[j])
                return false;
    }
    for (unsigned int i = 0; i < ENEMY_COUNT; ++i) {
        if (!map.IsFloor(enemyPositions[i].x, enemyPositions[i].y))
            return false;
        for (unsigned int j = 0; j < i; ++j)
            if ((enemyAliveMask & (1U << i)) && (enemyAliveMask & (1U << j)) &&
                enemyPositions[i] == enemyPositions[j])
                return false;
    }

    tick = tickIn;
    score = scoreIn;
    collectedCoins = collectedCoinsIn;
    complete = playerPositions[0] == map.goal ||
        ((connectedMask & 2) != 0 && playerPositions[1] == map.goal);
    seenInputs.clear();
    recentInputs.clear();
    for (unsigned int i = 0; i < 2; ++i) {
        players[i].position = playerPositions[i];
        players[i].hitPoints = playerHitPoints[i];
        players[i].invulnerabilityTicks = invulnerability[i];
        players[i].connected = (connectedMask & (1U << i)) != 0;
    }
    for (unsigned int i = 0; i < ENEMY_COUNT; ++i) {
        enemies[i].position = enemyPositions[i];
        enemies[i].alive = (enemyAliveMask & (1U << i)) != 0;
    }
    CollectCoins();
    return true;
}

void State::SetPlayerConnected(uint8_t playerId, bool connected)
{
    if (playerId >= 1 && playerId <= 2)
        players[playerId - 1].connected = connected;
}

void State::AdvanceTick(const std::vector<Input>& inputs)
{
    ++tick;
    uint8_t previousInvulnerability[2] = {
        players[0].invulnerabilityTicks, players[1].invulnerabilityTicks
    };
    std::vector<Input> ordered(inputs);
    std::sort(ordered.begin(), ordered.end(), InputLess);
    for (size_t i = 0; i < ordered.size(); ++i) {
        if (ordered[i].targetTick != tick)
            continue;
        if (ordered[i].messageHash != ComputeInputHash(ordered[i]))
            continue;
        ApplyInput(ordered[i]);
    }

    CollectCoins();
    if (!complete)
        MoveEnemies();
    for (unsigned int i = 0; i < 2; ++i)
        if (previousInvulnerability[i] > 0 && players[i].invulnerabilityTicks > 0)
            --players[i].invulnerabilityTicks;
}

bool State::ApplyInput(const Input& input)
{
    if (input.playerId < 1 || input.playerId > 2 ||
        !IsValidInputType(input.type) || input.messageHash != ComputeInputHash(input) ||
        input.targetTick != tick)
        return false;
    if (!seenInputs.insert(input.messageHash).second)
        return false;
    recentInputs.push_back(input.messageHash);
    while (recentInputs.size() > MAX_REMEMBERED_STATE_INPUTS) {
        seenInputs.erase(recentInputs.front());
        recentInputs.pop_front();
    }

    PlayerState& player = players[input.playerId - 1];
    if (input.type == INPUT_LEAVE) {
        if (input.playerId == 2)
            player.connected = false;
        return true;
    }
    if (input.type == INPUT_READY) {
        player.connected = true;
        return true;
    }
    if (!player.connected || complete)
        return false;

    switch (input.type) {
    case INPUT_MOVE_UP:
        ApplyMovement(input.playerId, 0, -1);
        break;
    case INPUT_MOVE_DOWN:
        ApplyMovement(input.playerId, 0, 1);
        break;
    case INPUT_MOVE_LEFT:
        ApplyMovement(input.playerId, -1, 0);
        break;
    case INPUT_MOVE_RIGHT:
        ApplyMovement(input.playerId, 1, 0);
        break;
    case INPUT_ATTACK:
        ApplyAttack(input.playerId);
        break;
    default:
        return false;
    }
    return true;
}

void State::ApplyMovement(uint8_t playerId, int dx, int dy)
{
    PlayerState& player = players[playerId - 1];
    int x = (int)player.position.x + dx;
    int y = (int)player.position.y + dy;
    if (x < 0 || y < 0 || x >= (int)MAP_WIDTH || y >= (int)MAP_HEIGHT ||
        !map.IsFloor(x, y))
        return;
    Position destination((uint8_t)x, (uint8_t)y);
    if (IsOtherPlayerAt(players, playerId, destination))
        return;
    player.position = destination;
    if (IsEnemyAt(enemies, destination))
        DamagePlayer(playerId);
    if (player.position == map.goal)
        complete = true;
}

void State::ApplyAttack(uint8_t playerId)
{
    const Position& position = players[playerId - 1].position;
    for (unsigned int direction = 0; direction < 4; ++direction) {
        int x = (int)position.x + DX[direction];
        int y = (int)position.y + DY[direction];
        if (x < 0 || y < 0 || x >= (int)MAP_WIDTH || y >= (int)MAP_HEIGHT)
            continue;
        Position target((uint8_t)x, (uint8_t)y);
        for (unsigned int i = 0; i < ENEMY_COUNT; ++i) {
            if (enemies[i].alive && enemies[i].position == target) {
                enemies[i].alive = false;
                return;
            }
        }
    }
}

void State::CollectCoins()
{
    for (uint8_t playerId = 1; playerId <= 2; ++playerId) {
        if (!players[playerId - 1].connected)
            continue;
        for (unsigned int coin = 0; coin < COIN_COUNT; ++coin) {
            uint8_t bit = (uint8_t)(1U << coin);
            if ((collectedCoins & bit) == 0 &&
                players[playerId - 1].position == map.coins[coin]) {
                collectedCoins |= bit;
                ++score;
            }
        }
    }
}

void State::DamagePlayer(uint8_t playerId)
{
    PlayerState& player = players[playerId - 1];
    if (player.invulnerabilityTicks > 0)
        return;
    if (player.hitPoints > 0)
        --player.hitPoints;
    player.invulnerabilityTicks = 2;
    if (player.hitPoints == 0) {
        player.position = map.playerStart[playerId - 1];
        player.hitPoints = 3;
    }
}

void State::MoveEnemies()
{
    for (unsigned int enemyIndex = 0; enemyIndex < ENEMY_COUNT; ++enemyIndex) {
        if (!enemies[enemyIndex].alive)
            continue;

        int targetPlayer = -1;
        int targetDistance = -1;
        std::vector<int> targetDistances[2];
        for (unsigned int playerIndex = 0; playerIndex < 2; ++playerIndex) {
            if (!players[playerIndex].connected || players[playerIndex].hitPoints == 0)
                continue;
            targetDistances[playerIndex] = DistancesFrom(map, players[playerIndex].position);
            int distance = targetDistances[playerIndex]
                [enemies[enemyIndex].position.y * MAP_WIDTH + enemies[enemyIndex].position.x];
            if (distance >= 0 && (targetPlayer < 0 || distance < targetDistance)) {
                targetPlayer = (int)playerIndex;
                targetDistance = distance;
            }
        }
        if (targetPlayer < 0)
            continue;

        for (unsigned int direction = 0; direction < 4; ++direction) {
            int x = (int)enemies[enemyIndex].position.x + DX[direction];
            int y = (int)enemies[enemyIndex].position.y + DY[direction];
            if (x < 0 || y < 0 || x >= (int)MAP_WIDTH || y >= (int)MAP_HEIGHT ||
                !map.IsFloor(x, y))
                continue;
            Position candidate((uint8_t)x, (uint8_t)y);
            bool occupied = false;
            for (unsigned int other = 0; other < ENEMY_COUNT; ++other)
                if (other != enemyIndex && enemies[other].alive &&
                    enemies[other].position == candidate)
                    occupied = true;
            if (occupied)
                continue;
            int candidateDistance = targetDistances[targetPlayer][y * MAP_WIDTH + x];
            if (candidateDistance >= 0 && candidateDistance < targetDistance) {
                enemies[enemyIndex].position = candidate;
                break;
            }
        }

        for (uint8_t playerId = 1; playerId <= 2; ++playerId)
            if (players[playerId - 1].connected &&
                players[playerId - 1].position == enemies[enemyIndex].position)
                DamagePlayer(playerId);
    }
}

uint64_t State::Tick() const
{
    return tick;
}

uint32_t State::Stage() const
{
    return map.stage;
}

uint32_t State::Score() const
{
    return score;
}

bool State::IsComplete() const
{
    return complete;
}

const Map& State::GetMap() const
{
    return map;
}

const PlayerState& State::GetPlayer(uint8_t playerId) const
{
    return players[playerId == 2 ? 1 : 0];
}

const EnemyState& State::GetEnemy(unsigned int index) const
{
    return enemies[index < ENEMY_COUNT ? index : 0];
}

uint8_t State::CollectedCoins() const
{
    return collectedCoins;
}

uint256 State::StateHash() const
{
    CDataStream stream(SER_GETHASH, PROTOCOL_VERSION);
    stream << map.mapHash << tick << map.stage << score << collectedCoins << complete;
    for (unsigned int i = 0; i < 2; ++i)
        stream << players[i].position << players[i].hitPoints
               << players[i].invulnerabilityTicks << players[i].connected;
    for (unsigned int i = 0; i < ENEMY_COUNT; ++i)
        stream << enemies[i].position << enemies[i].alive;
    return Hash(stream.begin(), stream.end());
}

}
